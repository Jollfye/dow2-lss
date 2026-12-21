// Last Stand lobby start slot adaptation.
// The component consults the versioned Validate caller context and verifies
// the game image and hook windows before changing native slot handling.
// Existing row and table guards remain responsible for their own writes.
//
// ---------------------------------------------------------------------------
// THE PROBLEM IT SOLVES (measured, not deduced)
//
// `GameInfo::Validate` (0x0041A271) refuses a one-human Last Stand start at its
// occupancy gate, because the count it builds reads ONE field of each GameInfo slot:
//
//   0x0041A42D  mov  eax,[edx]              ; playerType, the only counted field
//   0x0041A471  je   0x41A58A               ; type 7 is diverted BEFORE the count
//   0x0041A479  je   0x41A58A               ; type 8 is diverted BEFORE the count
//   0x0041A584  inc  dword ptr [ebp-0x24]   ; <- the occupancy count
//   0x0041A73B  cmp  dword ptr [ebp-0x24],2 ; / 0x0041A73F jl 0x41A75E -> out 0x0E
//   0x0041A741  cmp  ecx,2                  ; teams with players  / jl -> out 0x0E
//
// The population builder `FUN_0044618C` writes `playerType 8` for a `kind 0 /
// uid -1:-1` placeholder row (`0x00446703 mov dword ptr [esi],8`), and 8 is exactly
// one of the diverted values - so the row is invisible to the count. The measured
// one-human table is three rows with ONE occupied row (RUNTIME_OBSERVATIONS.md 4.49:
// `lobby_arbiter_table phase=gate_view ok=true count=3`, `[0] kind=0 uid=0x9c4132:0`,
// `[1]`/`[2] kind=0 uid=-1:-1`), so the count is 1 and the start is refused with
// "SendStartMessage - could not validate game info." (0x0108F6DC at 0x0044947E).
//
// A `kind 2` row instead takes the kind-2 arm, which writes a COUNTED playerType:
//
//   0x00446648  cmp  dword ptr [ebx],2      ; / jne 0x4466F2  -> the kind-0 arm
//   0x004466C8  mov  eax,[ebp-0x28] / mov ecx,[eax] / push eax / call [ecx+0x78]
//   0x004466D1  neg al / sbb eax,eax / and eax,0xFFFFFFFD / add eax,4
//   0x004466DF  mov  dword ptr [esi],eax    ; playerType := 1 (host) or 4 (client)
//   0x00446880  mov  eax,[ebx+0x68] / 0x00446883 mov [esi+0x58],eax   ; team
//
// and the teams gate needs a SECOND, different team. So the fix is one row of the
// builder's own copy: kind 0 -> 2, and a team different from the occupied row's.
//
// ---------------------------------------------------------------------------
// The builder loop bound aliases a histogram cell when team is -1.
//
// The builder's per-row loop does not count to `count`. It counts to a STACK SNAPSHOT
// of the count - and the loop body writes into the very cell that snapshot lives in:
//
//   0x00446443  mov  ebx,[ebp-0x1E0]        ; ebx := the table's count
//   0x00446449  mov  [ebp-0x40],ebx         ; *** the BOUND := ebx ***
//   0x00446490  xor  eax,eax / lea edi,[ebp-0x3C] / stosd / stosd
//                                           ; hist[0], hist[1] = [ebp-0x3C], [ebp-0x38]
//                                           ; - a TWO-dword array, and [ebp-0x40] is the
//                                           ;   dword immediately BELOW it
//   0x00446517  mov  eax,[ebx+0x68]         ; the row's TEAM (+0x68)
//   0x0044651A  lea  eax,[ebp+eax*4-0x3C]   ; &hist[team]
//   0x0044651E  inc  dword ptr [eax]        ; *** hist[team]++ ***
//   0x0044689C  cmp  eax,[ebp-0x40]         ; the exit test compares i against the BOUND
//   0x0044689F  jne  0x004464A2             ; ... by EQUALITY, not by `<`
//
// so a row whose team is -1 - the value the live one-human table reads on EVERY row
// (RUNTIME_OBSERVATIONS 4.49 and 4.61) - indexes `hist[-1]`, which IS [ebp-0x40], the
// bound itself. The body then increments its own bound once per such row:
//
//     bound = count + k,   k = the number of visited rows with team == -1
//
// A negative team increments the saved loop bound, so the loop can reach
// index == count and trigger the engine vector bounds assertion.
//
// CONSEQUENCES, and why this module's answer is the one it is:
//
//   * ADDING A ROW CANNOT FIX IT: with count = 4 and k >= 1 the bound is 4 + k, the
//     equality test still never fires, and the accessor asserts at index 4 instead of
//     3. The row count enters only through the bound snapshot.
//   * THE BOUND CANNOT BE PATCHED FROM HERE: [ebp-0x40] is a frame slot of THIS call
//     and this module's one hook site is 0x004461FF, before the bound is stored.
//   * THE FIX IS THAT **NO ROW MAY CARRY A TEAM OUTSIDE {0,1}**: {0,1} are exactly the
//     two cells hist[] owns, so an in-range team can never reach [ebp-0x40] (or any
//     other local), k becomes 0, and the loop exits at i == count - the index the
//     engine's own accessor accepts. The same pair is what `GameInfo::Validate` wants
//     (0x0041A728 walks the teams contiguously from 0; 0x0041A741 needs two of them).
//
// The clamp is therefore a THIRD kind of store in the same hook, on the same per-call
// copy (see RunFixUp): the occupied row and the FIRST placeholder keep exactly the
// values the pre-clamp design gave them, and EVERY OTHER row whose +0x68 is outside
// {0,1} is clamped to 1 - written ONLY when it is out of range, so a table that is
// already legal is left byte-for-byte untouched and vanilla lobbies are unaffected.
//
// The team clamp also handles a third countable row with an out-of-range
// team, while preserving all other guards.
//
// ---------------------------------------------------------------------------
// THE SITE, and the exact bytes at it (read out of the analysed image with the
// project's pinned Capstone; every address below is a VA in DOW2.exe):
//
//   0x004461F0  ff 50 04             call dword ptr [eax+4]   ; MI::vtbl+4 = 0x005F6E10
//                                                            ;   fills the 0x158-byte
//                                                            ;   record at [ebp-0x258]
//   0x004461F3  8b 35 78 5a 33 01    mov esi,[0x01335A78]     ; 6 bytes
//   0x004461F9  81 c6 18 01 00 00    add esi,0x118            ; 6 bytes
//   0x004461FF  8b fe                mov edi,esi              ; 2 bytes  <- THIS SITE
//   0x00446201  89 75 ec             mov [ebp-0x14],esi       ; 3 bytes  <- ... and this
//   0x00446204  e8 44 46 fd ff       call 0x0041A84D          ; the RESUME
//
// The window this module steals is the FIVE bytes at 0x004461FF - exactly two whole
// instructions, and exactly the length of one `E9 rel32`, so no padding byte is left
// behind and nothing of the stolen window survives the patch. Why here:
//
//   * it is AFTER the copy (`0x004461F0`) and BEFORE the per-row loop
//     (`0x004464A2`), so the handler's change is visible to the whole loop: the loop
//     indexes the table at `[ebp-0x1E8]` (count `[ebp-0x1E0]`, stride 0xC8,
//     `0x004464A5 lea esi,[ebp-0x1E8]` / `0x004464AB call 0x00402AFA`);
//   * it is the EARLIEST 5-byte whole-instruction window after the copy:
//     0x004461F3 and 0x004461F9 are six bytes each, so the first window that fits is
//     0x004461FF - taking the copy's own next two instructions;
//   * the 0xC8 table exists from the moment the copy returns: `[ebp-0x1E8]` is
//     `[ebp-0x258]+0x70` and `[ebp-0x1E0]` is `[ebp-0x258]+0x78`, because
//     `0x00579550` refreshes `record+0x1D8` (`0x00579592 lea edi,[esi+0x1d8]`) and
//     then hands `record+0x168` to the copy (`0x005795A2 add esi,0x168`), so
//     `record+0x1D8 == copy+0x70`;
//   * neither instruction writes a flag, so the resume point's flags are the site's
//     own - which is what lets the stub hand them back EXACTLY (see below);
//   * it overlaps no game-state telemetry hook window: the game-state telemetry's only two sites in this
//     function are `mark_populate` at 0x0044618C (5 bytes, 0x0044618C..0x00446190)
//     and `lobby_arbiter_table_helper` at 0x00446443 (6 bytes, 0x00446443..0x00446448).
//
// ---------------------------------------------------------------------------
// Emitted stub: instruction offsets are part of the contract.
//
//   off  bytes            meaning
//    0   9C                pushfd
//    1   60                pushad
//    2   55                push ebp                   ; cdecl argument 1 = the builder frame
//    3   B8 <handler>      mov eax, SlRowHandler
//    8   FF D0             call eax
//   10   83 C4 04          add esp, 4                 ; clean the one argument
//   13   61                popad                      ; every register back (POPAD writes no flags)
//   14   9D                popfd                      ; the ENTRY flags back AND ESP = the entry ESP
//   15   8B FE             mov edi, esi               ; stolen instruction 1, replayed
//   17   89 75 EC          mov [ebp-0x14], esi        ; stolen instruction 2, replayed
//   20   E9 <rel32>         jmp 0x00446204             ; the resume
//
//   total 25 bytes; the one rel32 field is at offset 21 and its instruction ends at
//   25. Every rel32 is computed modulo 2^32 from the stub's own address, so an
//   allocation on the far side of the 32-bit wrap still resolves (unit-tested).
//
//   Why each step is the one it is:
//   * `pushfd`/`pushad` capture the engine's flags and registers before anything
//     else runs; `popad` puts every register back; `popfd` puts the FLAGS back and
//     sets ESP = the entry ESP in the same instruction. The stolen instructions
//     write no flags, so the flags at the resume point in vanilla ARE the entry
//     flags - `popfd` is therefore an exact reproduction, not an approximation. This
//     is the one place this stub differs from start eligibility's, and for a stated reason:
//     start eligibility's window contained the comparison whose flags the continuation
//     consumes, so its stub REPRODUCES the comparison; ours contains two `mov`s, so
//     the correct flags are the entry flags and are restored literally.
//   * `add esp, 4` (not `add esp, 8`): the stub pushes ONE argument.
//   * THE REPLAY COMES AFTER `popad`, and the order is forced: `mov edi,esi` writes
//     EDI, and `popad` would overwrite EDI with the block's saved value - replaying
//     before `popad` would silently undo the replay. The stub therefore calls the
//     handler first, restores the machine, and only then performs the two stolen
//     instructions.
//   * the stack at the resume is the engine's own: the stub is entered with ESP = E,
//     `popfd` leaves ESP = E, the replayed instructions touch no stack, and the
//     `jmp` does not either. Proven by EXECUTING the bytes (SlStubExecSelfTest).
//
// ---------------------------------------------------------------------------
// THE HANDLER AND THE DECISION.
//
//   arg   = [frame+8]      the builder's argument. TWO passes are acted on, because
//                          both of their `Validate` results are consumed:
//                            0 = the host start   (0x00449475 -> 0x0044947A test al,al)
//                            1 = the dispatcher   (0x00447475 -> 0x0044747A jmp 0x00447469
//                                                  test al,al / else xor al,al, which the
//                                                  local delegate consumes at 0x00475F3A /
//                                                  je 0x00475F45, skipping StartGame)
//                          anything else refuses (guard=arg_unsupported);
//   begin = [frame-0x1E8]  the copy's 0xC8 table (begin)
//   count = [frame-0x1E0]  ... and its count
//
// The handler acts only when ALL of these hold (each guard is named, and a refusal
// writes NOTHING):
//
//   arg_unsupported              arg is 0 or 1
//   count_unreadable/no_frame    the frame, [frame+8], [frame-0x1E8] and [frame-0x1E0] read
//   count_range                  1 <= count <= 8
//   table_null                   begin != 0
//   table_unreadable             ONE page check over the WHOLE span count*0xC8
//   table_unwritable             ... and the same span is writable (a store into a
//                                readable-but-read-only page would fault)
//   no_placeholder               a row with +0x00 == 0 AND +0x08 == +0x0C == -1 exists
//   occupied_not_one             exactly ONE row has a set uid pair; a 2- or 3-human
//                                lobby (and every non-Last-Stand mode) stays vanilla
//
// Clamp out-of-range teams on all countable rows, including a third row.
//
// "A set uid pair" is the engine's own test (`0x004466F2 mov eax,[ebx+8]` /
// `0x004466F5 and eax,[ebx+0xc]` / `0x004466F8 cmp eax,-1`): set iff
// (lo & hi) != 0xFFFFFFFF. The placeholder test is stricter, because the engine's own
// ctor is what writes it (`0x005375B9`/`0x005375BC mov [edi+8]/[edi+0xc],-1`): both
// dwords must be exactly 0xFFFFFFFF.
//
// Then the stores follow. There are at most 2 + count of them, all inside the same
// call's copy:
//
// Set the placeholder kind to 2 and its team to the complement of the
// occupied team in {0,1}. Normalize an occupied out-of-range team to 0.
// Clamp any other out-of-range team to 1 to prevent hist[-1] from aliasing
// the loop bound. Preserve rows whose teams are already valid; changes are
// confined to the guarded per-call copy.
//
// The first two rows are exactly the two the pre-clamp design wrote, with exactly the
// values it wrote: the clamp never revisits them.
//
// Both population passes operate on the same guarded per-call copy, destroyed
// at 0x00446388. Normalize only the placeholder and out-of-range team fields.
//
// Validate requires two populated teams and rejects gaps for this shape.
// Normalize teams to {0,1}; retain the native UID, names, container and ordinal.
//
// ---------------------------------------------------------------------------
// WHY THIS IS TRANSIENT, and why NO ENGINE-OWNED MEMORY IS WRITTEN.
//
// The table this module writes is the builder's OWN per-call copy, and the chain is
// read out of the image end to end:
//
//   0x004461E8  lea  ecx,[ebp-0x258]        ; the out buffer, in FUN_0044618C's frame
//   0x004461F0  call dword ptr [eax+4]      ; MI::vtbl+4 = 0x005F6E10
//   0x005F6E45  call ecx                    ; ps vtbl+8 = 0x00579550
//   0x005795B6  call 0x00578E60             ; (out buffer, record+0x168)
//   0x00578E6F  call 0x0040FF68             ; the record copy helper, (dst, src)
//   0x00410000  lea  eax,[ebx+0x70] / push / lea eax,[esi+0x70] / push
//   0x00410008  call 0x00411CB2             ; *** the 0xC8 table is COPIED ***
//   0x00411D19  call 0x0041202E             ; source element: imul eax,eax,0xC8 / add eax,[esi]
//   0x00411D25  call 0x00402AFA             ; DESTINATION element: dst->begin + i*0xC8
//   0x00411D32  call 0x00411F16             ; field-wise copy src element -> dst element
//
// `0x00411CB2` is the vector copy constructor: it grows the DESTINATION
// (`0x00411CF3 call 0x0041205D`, whose grow path allocates through the import at
// `0x004120E2`) and then copies every element into the destination's own storage. The
// `begin` pointer the handler reads out of `[frame-0x1E8]` therefore points at an
// allocation that belongs to the builder's copy, NOT at the engine's `record+0x1D8`.
//
// The copy is destroyed by the engine's own destructor before `FUN_0044618C` returns:
// every exit path runs `0x0044636D` -> `0x0044637D or dword ptr [ebp-4],-1` ->
// `0x00446381 lea eax,[ebp-0x258]` -> `0x00446388 call 0x00401794` (the record
// destructor, which destroys the table vector and frees its storage). The successful
// tail reaches the same place through `0x00446936 mov bl,[ebp-0xD]` /
// `0x00446939 jmp 0x0044636D`. (NOTE, recorded because it is a correction: the
// per-row temporary is destroyed at `0x00446891 call 0x00404AEF`, which is NOT the
// copy's destructor - the copy's is the `0x00446388` call above.)
//
// So: the write cannot outlive the call, cannot be seen by any other call - the engine
// rebuilds the copy from the record on the next invocation - and cannot reach engine
// state. With the module not loaded, the run is byte-for-byte vanilla.
//
// ---------------------------------------------------------------------------
// Field table: offsets and corresponding engine instructions.
//
//   what                     offset            proof in the analysed image
//   table begin              [ebp-0x1E8]       0x004464A5 lea esi,[ebp-0x1E8] + 0x00402AFA
//                                             (0x00402B26 add eax,[esi] = begin, 0x00402AFA
//                                              cmp edi,[esi+8] = count)
//   table count              [ebp-0x1E0]       0x00446443 mov ebx,[ebp-0x1E0]
//   row stride               0xC8              0x00402B20 imul eax,eax,0xC8
//   row kind                 +0x00             0x00446648 cmp dword ptr [ebx],2
//   row uid lo / hi          +0x08 / +0x0C     0x004466F2 mov eax,[ebx+8] /
//                                             0x004466F5 and eax,[ebx+0xc] /
//                                             0x004466F8 cmp eax,-1
//   row team                 +0x68             0x00446880 mov eax,[ebx+0x68] /
//                                             0x00446883 mov [esi+0x58],eax
//   builder argument         [ebp+8]           0x00446717 cmp dword ptr [ebp+8],1
//                                             (and 0x004461BF ret 4: one argument)
//   (NOT touched) uid pair   +0x08 / +0x0C     left -1:-1: 0x00610E30 mov al,1
//   (NOT touched) strings    +0x10/+0x1C/+0x28/+0x34   copied by 0x00411F16's 0x00410263 call
//   (NOT touched) +0x84 blob +0x84            0x00411F89 call 0x00410263(&dst+0x84,&src+0x84)
//   (NOT touched) ordinal    +0x98             0x004467EB mov eax,[ebx+0x98] /
//                                             0x004467F1 mov [esi+0x98],eax
//
// ---------------------------------------------------------------------------
// WHAT THIS MODULE DOES NOT DO, and the safety property it must keep:
//
// The handler calls no engine function and edits only the bounded per-call
// builder copy. It handles population arguments 0 and 1 and refuses others.
// Game identity, site bytes, resume, structural anchors, branch targets and
// readback are verified before patching. Standalone logs use guarded paths.
//
// ===========================================================================
// THE SECOND SITE (additive): THE `MATY` PAIR IN `GameInfo+0xD60`, REMOVED IMMEDIATELY
// BEFORE THE ENGINE'S OWN MOD VALIDATOR RUNS
//
// The native MOD validator also checks the option vector before start.
//
//   10:23:28.06  Warning: option ID not found (MATY)
//   10:23:28.06  GAMEINFO -- option out of range
//   ScaleformFrontEnd::StartGame: Mod failed validation: 16
//   -- FATAL EXIT --
//
// The validator uses the following native registry and option layout:
//
//   * `ScaleformFrontEnd::StartGame` = 0x0045B9EB; it calls `GameInfo::Validate`
//     (0x0041A271) at 0x0045BA3A and, when THAT returned true (the run's own game-state telemetry log
//     says `STARTGAME_VALIDATE result:1`), the MOD validator 0x0041B9DC at 0x0045BA6F;
//   * the mod validator has exactly two failure codes: **16**
//     (`0x0041BA7F mov dword ptr [eax],0x10`, "GAMEINFO -- option out of range") and 17
//     (the slot-race half). 16 is the OPTION-LIST check:
//
//       0041b9ea 8d 83 60 0d 00 00   lea  eax,[ebx+0xd60]      ; ebx = arg1 = GameInfo
//       0041b9f0 8b 78 04            mov  edi,[eax+4]          ; end
//       0041b9f3 2b 38               sub  edi,[eax]            ; - begin
//       0041b9f5 c1 ff 03            sar  edi,3                ; count = (end-begin)/8
//       0041b9fa ...                 per pair: FUN_0079FBB0(id, value)
//       0041ba10 74 5e               je   0x41ba70            ; -> out-code 16
//       0041ba6d c2 08 00            ret  8                    ; two 4-byte stack args
//
// FUN_0079FBB0 admits registered IDs and values below each ID maximum.
// MATY is not registered; the Last Stand builder normally drops the final
// MATY pair from its option block before validation.
//
// ---------------------------------------------------------------------------
// WHAT THIS SITE DOES, AND WHY IT IS A REPAIR AND NOT A BYPASS
//
// The invariant the engine enforces is: every pair in `GameInfo+0xD60` must have an id
// in the registry and a value below that id's maximum. Vanilla satisfies it on this path
// BECAUSE the builder's `count-1` copy removes the trailing `MATY`; the checked-in shape
// of a vanilla three-human Last Stand is therefore exactly "the option vector, without
// `MATY`". This module restores that shape, and then the engine's own validator runs,
// unmodified, on the repaired vector - the stub REPLAYS the stolen `call 0x0041B9DC` and
// the engine's own `test al,al` at 0x0045BA74 consumes its AL exactly as before. Nothing
// is skipped, nothing is forced, no verdict is rewritten: invalid input data is repaired
// before the check that refuses it, and the check still decides.
//
// The removal is one dword - `[gi+0xD64] -= 8` - which is the EXACT INVERSE of the
// engine's own advance `0x0041B2CB add dword ptr [ecx+4],8` in that vector's
// `push_back`: the element is dropped from the live range, its storage stays owned by
// the vector, and nothing is freed. When the `MATY` pair is not the last one, the last
// pair is moved over it first (two 8-byte moves: one load of the last pair, one store
// into the `MATY` slot), so every pair that stays in the vector keeps its own id and
// value.
//
// `MATY` is also read back elsewhere (`0x00407B2A`, `0x0040FEE4`, `0x0045CD62`) to pick
// the game-module identity, and that cannot break: in vanilla `GameInfo+0xD60` NEVER
// contains it - the builder's `count-1` copy is what removes it - so the repaired vector
// is bit-for-bit the shape the engine itself produces.
//
// The log carries the diagnosis for the next run: the WHOLE pre-shape and post-shape
// (count and every `{id, value}` pair, ids printed as four characters MSB-first, exactly
// like the engine's own warner at 0x0079E9D9) plus whether `VPTK`/`SLOC`/`RSST` are
// present. If one of them is already missing the log says so as a finding and the vector
// is left as the engine built it apart from the `MATY` removal - nothing is re-added and
// no value is ever changed.
//
// ---------------------------------------------------------------------------
// THE ORDERING PROOF (why the change is visible where it must be)
//
//   start slots site 1   0x004461FF   the builder's row walk (this module's first site)
//   builder copy     0x004463EF   the `count-1` option copy into GameInfo+0xD60
//   start slots site 2   0x0045BA6F   the mod-validator call inside StartGame
//
// The first site runs inside `FUN_0044618C` before its own option copy; the option copy
// fills the vector; and the mod validator is called much later, from a different function,
// on the start path both passes share. So a write at the second site is seen by the very
// call it repairs, and by nothing earlier.
//
// ---------------------------------------------------------------------------
// THE SECOND STUB (34 bytes) AND THE CALLING CONVENTION
//
// `0x0045BA6F e8 68 ff fb ff` is one whole `call 0x0041B9DC`; its 5 bytes are exactly one
// `E9 rel32`, so the patch needs no padding byte. The callee takes TWO 4-byte stack
// arguments and pops them itself (`0x0041BA6D c2 08 00 ret 8`): arg1 = the GameInfo (the
// LAST push, `0x0045BA6C push dword ptr [ebp-4]`), arg2 = the out-code slot
// (`0x0045BA68 lea eax,[ebp+8] / push eax`). So at the call the pointer the handler needs
// IS on the stack, and the stub takes it from there - and it reads the provenance root
// itself, so the handler can compare the two:
//
//   off  0  9c                pushfd
//   off  1  60                pushad
//   off  2  ff 35 <root>      push dword ptr [0x01335A78] ; arg2 = the engine's own root
//   off  8  ff 74 24 28       push dword ptr [esp+0x28]   ; arg1 = the call's own GameInfo
//   off 12  b8 <handler>      mov eax, SlMatyHandler
//   off 17  ff d0             call eax
//   off 19  83 c4 08          add esp, 8                  ; the TWO arguments
//   off 22  61                popad
//   off 23  9d                popfd
//   off 24  e8 <rel32>        call 0x0041B9DC             ; the STOLEN instruction, replayed
//   off 29  e9 <rel32>        jmp  0x0045BA74             ; the resume (test al,al)
//
// After `pushfd` (4) and `pushad` (32) the entry ESP sits at `[esp+0x24]`, so once the root
// is pushed the GameInfo is at `[esp+0x28]` - `kMatyStubArgDisp` pins 0x28 and both the ESP
// model and the executed-stub check verify it. The replay happens AFTER `popad`/`popfd`, so
// the callee is entered with the site's own registers, flags and stack: exactly the state
// the engine's own `call` would have created. The callee's `ret 8` pops both arguments, so
// the stub's continuation sees ESP = the site's ESP + 8 - precisely what vanilla's
// continuation sees - and the `jmp` then reaches 0x0045BA74 with the validator's AL intact.
//
// ---------------------------------------------------------------------------
// THE SECOND HANDLER'S GUARDS (all evaluated before the first write, each named and
// counted; a refusal writes NOTHING) and the rollback
//
//   no_gi                  the pointer the stub pushed is not null
//   gi_mismatch            gi == root + 0x118, where root is what the STUB read from the
//                          pinned global 0x01335A78 - the project's known provenance,
//                          compared live and never assumed
//   header_unreadable      the 12-byte header at gi+0xD60 is readable (VirtualQuery)
//   header_unwritable      ... and writable (a store into a read-only page would fault)
//   table_null             begin != 0
//   table_order            end >= begin
//   table_stride           (end - begin) % 8 == 0
//   count_range            1 <= count <= 64
//   table_unreadable       ONE page check over the whole span count*8
//   table_unwritable       ... and the same span is writable
//   duplicate              exactly ONE `MATY` pair: two of them is a state this module
//                          does not understand, so it refuses instead of half-fixing
//   idx_range              the pure rule's own bound (the scan cannot produce it)
//   end_readback           after the store, the end word really holds end-8; the store
//                          DID happen, so this path UNDOES it (see below)
//
// No `MATY` pair at all is not a refusal: it is the vanilla three-player shape, the
// handler writes NOTHING (proved by a whole-image diff in the self-test) and logs
// MATYFIX_NONE.
//
// ROLLBACK ON `DLL_PROCESS_DETACH`: the record of the LAST repair (the vector's begin, the
// end words, the index, the dropped pair's value and what was written into its slot) is
// restored - the moved pair first, then the end word - and EACH write happens only while
// the value is still this module's: the header must still name the same begin, the end must
// still be the value this module wrote, and the slot must still hold the pair it wrote.
// The pages are re-checked with VirtualQuery first. Nothing is ever freed, and no container
// this module did not repair is touched.
//
// The hook path makes NO engine call and NO allocation of its own: the handler reads
// memory, writes at most three dwords of the vector it repairs and logs. The only engine
// call in the path is the stolen `call 0x0041B9DC` itself, replayed by the stub because
// that is the instruction the patch displaced - the validator MUST still run.

#include <windows.h>
#include "../runtime/game_image/native_memory_guard.h"
#include <stdio.h>
#include "../runtime/game_image/product_session_gate.h"
#include "../game_state/validate_gate/game_state_validate_context.h"
#if defined(LSS_UNIFIED_RUNTIME)
#include "../runtime/game_image/component_contract.h"
#include "../runtime/services/diagnostics_sink.h"
#include "../runtime/game_image/verified_game_image.h"
#endif

namespace sl {

// ===========================================================================
// 1. the pinned build, the site, and every constant the checks depend on
// ===========================================================================
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;

// --- the patch window: FIVE bytes at 0x004461FF ----------------------------
const unsigned kSiteVa    = 0x004461FFu;   // mov edi,esi
const unsigned kSiteSteal = 5u;            // two whole instructions == one `E9 rel32`
const unsigned char kSiteBytes[kSiteSteal] = { 0x8B, 0xFE, 0x89, 0x75, 0xEC };

// The two stolen instructions, one pin each, so the stub's replay can be checked
// against the bytes it claims to reproduce.
const unsigned kReplay1Va = 0x004461FFu;                                   // mov edi,esi
const unsigned char kReplay1Bytes[2] = { 0x8B, 0xFE };
const unsigned kReplay2Va = 0x00446201u;                                   // mov [ebp-0x14],esi
const unsigned char kReplay2Bytes[3] = { 0x89, 0x75, 0xEC };

// The single place the stub hands control back to. It is the instruction after the
// stolen window and it must still be the engine's own instruction.
const unsigned kResumeVa = 0x00446204u;                                    // call 0x0041A84D
const unsigned char kResumeBytes[5] = { 0xE8, 0x44, 0x46, 0xFD, 0xFF };

const unsigned kBuilderEntryVa = 0x0044618Cu;      // FUN_0044618C, the population builder

// Structural anchors of the path this module depends on. They are not decoration:
// if any of them changes, the arm our change targets, the field the engine reads, or
// the call that consumes Validate is no longer the analysed one, and the install
// refuses instead of patching a build whose semantics moved.
const unsigned kCopyCallVa = 0x004461F0u;          // call dword ptr [eax+4]  (MI::vtbl+4)
const unsigned char kCopyCallBytes[3] = { 0xFF, 0x50, 0x04 };
const unsigned kKindArmVa = 0x00446648u;           // cmp dword ptr [ebx],2
const unsigned char kKindArmBytes[3] = { 0x83, 0x3B, 0x02 };
const unsigned kTeamWriteVa = 0x00446883u;         // mov [esi+0x58],eax
const unsigned char kTeamWriteBytes[3] = { 0x89, 0x46, 0x58 };
const unsigned kValidateCallVa = 0x004468F0u;      // call 0x0041A25B (GameInfo::Validate)
const unsigned char kValidateCallBytes[5] = { 0xE8, 0x66, 0x39, 0xFD, 0xFF };
const unsigned kCopyDestroyVa = 0x00446388u;       // call 0x00401794 (the copy's destructor)
const unsigned char kCopyDestroyBytes[5] = { 0xE8, 0x07, 0xB4, 0xFB, 0xFF };
const unsigned kCopyDestroyOwnerVa = 0x00446381u;  // lea eax,[ebp-0x258] just before it
const unsigned char kCopyDestroyOwnerBytes[6] = { 0x8D, 0x85, 0xA8, 0xFD, 0xFF, 0xFF };

// The patch window must not overlap the two game-state-owned windows.
const unsigned kGameStateMarkPopulateVa = 0x0044618Cu;   // 5 bytes: 0x0044618C..0x00446190
const unsigned kGameStateTableHelperVa  = 0x00446443u;   // 6 bytes: 0x00446443..0x00446448

// These instruction anchors document the histogram/loop-bound alias; the
// component does not patch them.
const unsigned kLoopBoundStoreVa = 0x00446449u;     // mov [ebp-0x40],ebx   the BOUND := count
const unsigned kLoopBoundStoreBytes[3] = { 0x89, 0x5D, 0xC0 };
const unsigned kLoopHistZeroVa = 0x00446490u;       // xor eax,eax / lea edi,[ebp-0x3C] / stosd / stosd
const unsigned kLoopHistZeroBytes[7] = { 0x33, 0xC0, 0x8D, 0x7D, 0xC4, 0xAB, 0xAB };
const unsigned kLoopTeamLoadVa = 0x00446517u;       // mov eax,[ebx+0x68]   the row's team
const unsigned kLoopTeamLoadBytes[3] = { 0x8B, 0x43, 0x68 };
const unsigned kLoopHistLeaVa = 0x0044651Au;        // lea eax,[ebp+eax*4-0x3C]  &hist[team]
const unsigned kLoopHistLeaBytes[4] = { 0x8D, 0x44, 0x85, 0xC4 };
const unsigned kLoopHistIncVa = 0x0044651Eu;        // inc dword ptr [eax]  hist[team]++
const unsigned kLoopHistIncBytes[2] = { 0xFF, 0x00 };
const unsigned kLoopExitCmpVa = 0x0044689Cu;        // cmp eax,[ebp-0x40]   i vs the BOUND
const unsigned kLoopExitCmpBytes[3] = { 0x3B, 0x45, 0xC0 };
const unsigned kLoopExitJneVa = 0x0044689Fu;        // jne 0x004464A2       ... by EQUALITY
const unsigned kLoopExitJneBytes[6] = { 0x0F, 0x85, 0xFD, 0xFB, 0xFF, 0xFF };

// --- the builder frame slots the handler reads ------------------------------
const unsigned kFrameArgOffset     = 8u;      // [ebp+8]     the builder's argument
const unsigned kFrameTableBeginOffset = 0x1E8u;  // [ebp-0x1E8] the copy's table (begin)
const unsigned kFrameTableCountOffset = 0x1E0u;  // [ebp-0x1E0] ... and its count
const unsigned kFrameReplaySlotOffset = 0x14u;   // [ebp-0x14]  what the stub replays into
// The two frame slots the LOOP's own arithmetic owns, and the reason the clamp exists:
// [ebp-0x3C]/[ebp-0x38] are hist[0]/hist[1], the array is TWO dwords wide, and
// [ebp-0x40] - one dword BELOW hist[0] - is the loop's bound (0x00446449/0x0044689C).
// The row-fix check's loop-bound proof writes exactly these three cells, on purpose.
const unsigned kFrameHistOffset  = 0x3Cu;     // [ebp-0x3C] hist[0]; [ebp-0x38] is hist[1]
const unsigned kFrameBoundOffset = 0x40u;     // [ebp-0x40] the bound the inc aliases

// --- the 0xC8 row, and the two fields this module writes --------------------
const unsigned kRowStride      = 0xC8u;       // 0x00402B20 imul eax,eax,0xC8
const unsigned kRowKindOffset  = 0x00u;       // 0x00446648 cmp dword ptr [ebx],2
const unsigned kRowUidLoOffset = 0x08u;       // 0x004466F2 mov eax,[ebx+8]
const unsigned kRowUidHiOffset = 0x0Cu;       // 0x004466F5 and eax,[ebx+0xc]
const unsigned kRowTeamOffset  = 0x68u;       // 0x00446880 mov eax,[ebx+0x68]
const unsigned kKindPlaceholder = 0u;         // the kind a `uid -1:-1` spare row carries
const unsigned kKindSpare       = 2u;         // the kind whose arm writes a counted type
const unsigned kUnset = 0xFFFFFFFFu;          // `-1:-1`: the uid pair the engine's ctor writes
// The TWO population passes this module acts on. `FUN_0044618C` has two callers on the
// start path and BOTH of their return values are consumed:
//   0x00449475  push 0 / call 0x44618C   the host start  -> 0x0044947A test al,al / jne,
//                                        else "SendStartMessage - could not validate game info."
//   0x00447475  push 1 / call 0x4469B1   the dispatcher  -> 0x0044747A jmp 0x00447469
//                                        test al,al / jne 0x00447483, else xor al,al ->
//                                        the local delegate's own test at 0x00475F3A / je
//                                        0x00475F45 skips ScaleformFrontEnd::StartGame)
// so BOTH passes' `Validate` decides whether the match starts. Every other argument is
// refused by name.
const unsigned kHostStartArg  = 0u;            // the host start's pass
const unsigned kDispatcherArg = 1u;            // the dispatcher's second pass (0x00447475)
// The highest occupied-row team this module can use AS IS: two rows can only produce the
// team pair {0,1} (the engine's contiguous-teams step at 0x0041A728). A team outside that
// pair is NORMALISED to 0 on the occupied row - the human's canonical team - with the
// placeholder taking the complement 1 (see the header and the README).
const unsigned kMaxOccupiedTeam = 1u;
const unsigned kCanonicalTeam   = 0u;
// The TEAM CLAMP's value: every row other than the occupied row and the first placeholder
// whose +0x68 is outside {0,1} takes this one. It is 1 for the same reason the placeholder
// takes 1 (the two teams the engine's contiguous-teams step can be satisfied with), and it
// is the whole fix for the loop bound that aliases hist[-1] = [ebp-0x40]: an in-range team
// can only index hist[0] or hist[1], so the bound is never incremented, k is 0, and the
// loop exits at i == count.
const unsigned kClampedTeam     = 1u;
// The ceiling this module will ever walk. The engine's GameInfo slot vector is resized
// to exactly 8 (0x004463A4 push 8 / 0x004463A7 call 0x0041A21E) and the measured table
// count is 3 (one human) or 8; 8 is the engine's own number.
const unsigned kMaxRows = 8u;
const unsigned kNoPlaceholder = 0xFFFFFFFFu;

// ===========================================================================
// Race repair guards the builder against an invalid race ID or null race bag.
//
// In `FUN_0044618C`, for each 0xC8 row it reaches
//     0x0044680C  cmp dword ptr [ebx+0x70],0xFF     ; the row's own race id
//     0x00446813  jne 0x0044684C                    ; != 0xFF -> use the ROW's id
//     ... the 0xFF arm:
//     0x0044681E  mov eax,[ebp-0x8C]                ; the FRAME's hero/title id
//     0x00446824  mov [esi+0x1C],eax                ; -> the new slot
//     0x0044682D  mov eax,[ebp-0x90]                ; the FRAME's race id
//     0x0044682D  call 0x007A02C0                   ; race id -> the ANSI race name
//     0x00446832  lea ecx,[esi+0x10] / call 0x00410078   ; -> slot+0x10 (the name)
//     0x00446843  mov [esi+0x28],eax                ; -> slot+0x28 (the id)
//     0x00446846  mov byte ptr [esi+0x20],1         ; the "hero title present" flag
// (The non-0xFF arm reads the same two fields off the ROW instead:
//  0x0044684C mov eax,[ebx+0x6C] / 0x00446852 mov eax,[ebx+0x70].)
//
// Both locals start at -1 and receive hero defaults only when row+0x8C is set.
// An invalid race value can yield Unknown_Race and an unusable race bag.
//
// Write the two frame dwords consumed by the race lookup and the two row
// fields used for its debug output. A valid race ID resolves to a loaded
// type-4 group and its race bag. Frame race, hero, and title-presence
// fields are at EBP-0x90, EBP-0x8C, and EBP-0x88 respectively.
const unsigned kFrameRaceIdOffset   = 0x90u;   // [ebp-0x90] -> slot+0x28 via 0x0044682D
const unsigned kFrameHeroIdOffset   = 0x8Cu;   // [ebp-0x8C] -> slot+0x1C via 0x0044681E
const unsigned kFrameTitleFlagOffset= 0x88u;   // [ebp-0x88] (byte) -> slot+0x24 via 0x0044686F
// The row fields the same code compares and (in the other arm) reads.
const unsigned kRowRaceIdOffset = 0x70u;       // 0x0044680C cmp [ebx+0x70],0xFF
const unsigned kRowHeroIdOffset = 0x6Cu;       // 0x0044684C mov eax,[ebx+0x6C]
const unsigned kRowDefaultsOffset = 0x8Cu;     // 0x00446815 cmp [ebx+0x8C],0 (the gate on 0x00445D07)
// The "no race set" sentinel the engine itself tests for.
const unsigned kRaceUnset = 0xFFu;
// The engine registers eight Last Stand races in this table's order; its
// race lookup maps the corresponding native names and IDs.
const unsigned kRaceCount = 8u;
const char* const kRaceNames[kRaceCount] = {
    "eldar", "ork", "marine", "tyranid", "chaos", "imperial_guard", "tau", "necron"
};
// Bounds for the log's per-row race list.
const unsigned kMaxRaceRows = kMaxRows;

// --- the emitted stub ------------------------------------------------------
const unsigned kStubLength = 25u;
const unsigned kStubOffCall           = 8u;    // call eax
const unsigned kStubOffAddEsp         = 10u;   // add esp, 4
const unsigned kStubOffPopad          = 13u;   // popad
const unsigned kStubOffPopfd          = 14u;   // popfd   (flags back AND ESP back)
const unsigned kStubOffReplay1        = 15u;   // mov edi,esi
const unsigned kStubOffReplay2        = 17u;   // mov [ebp-0x14],esi
const unsigned kStubOffJmpResume      = 20u;   // jmp 0x00446204  (E9 rel32)
const unsigned kStubOffJmpRel32Field  = 21u;   // ... the rel32 dword itself
const unsigned kStubRelFieldSize      = 4u;
const unsigned kStubArgBytes          = 4u;    // one cdecl argument

// ===========================================================================
// 1b. THE SECOND SITE: the `MATY` pair dropped from `GameInfo+0xD60` immediately
//     before the engine's own mod validator runs (see the header comment).
// ===========================================================================
// --- the second patch window: FIVE bytes at 0x0045BA6F ----------------------
// 0x0045BA6F  e8 68 ff fb ff        call 0x0041B9DC      <- THE SITE (stolen whole)
// 0x0045BA74  84 c0                 test al,al           <- THE RESUME, the engine's
// 0x0045BA76  75 14                 jne  0x0045BA8C      own consumption of its AL
const unsigned kMatySiteVa    = 0x0045BA6Fu;
const unsigned kMatySiteSteal = 5u;               // one whole `E8 rel32`
const unsigned char kMatySiteBytes[kMatySiteSteal] = { 0xE8, 0x68, 0xFF, 0xFB, 0xFF };

// The callee the stolen call reaches: the engine's MOD validator (0x0041B9DC), whose
// only two failure codes are 16 (`0x0041BA7F mov dword ptr [eax],0x10`, the option
// check) and 17 (the slot race half). It is `__stdcall`-shaped for two 4-byte stack
// arguments: `0x0041BA6D c2 08 00 ret 8`, AL = the verdict, arg2 = the out-code slot.
// The stub REPLAYS the engine's own call - it does not call anything of its own - so
// the validator still runs, unmodified, on the repaired vector.
const unsigned kMatyCallVa    = 0x0041B9DCu;
const unsigned kMatyResumeVa  = 0x0045BA74u;      // = kMatySiteVa + kMatySiteSteal
const unsigned char kMatyResumeBytes[4] = { 0x84, 0xC0, 0x75, 0x14 };  // test al,al / jne
const unsigned kStartGameEntryVa = 0x0045B9EBu;   // ScaleformFrontEnd::StartGame

// The GameInfo the stolen call's FIRST stack argument carries, and the provenance the
// handler cross-checks it against: `0x0045B9FC lea edi,[eax+0x118]` with
// `0x0045B9F4 mov eax,[0x01335A78]`, stored at `0x0045BA02 mov [ebp-4],edi` and pushed
// as the call's last argument at `0x0045BA6C push dword ptr [ebp-4]`.
const unsigned kGameInfoRootVa   = 0x01335A78u;   // the manager global the root is read from
const unsigned kGameInfoOffset   = 0x118u;        // GameInfo = *(root) + 0x118

// --- SOLO's caller-scoped native validation exception ----------------------
// This 11-byte window is exactly the two native minimum checks: occupancy >= 2,
// then (when strictTeams is set) two teams with players. Both comparisons are
// preserved for every denied/non-SOLO call; the exception rejoins after them.
const unsigned kSoloValidateSiteVa = 0x0041A73Bu;
const unsigned kSoloValidateSiteSteal = 11u;
const unsigned char kSoloValidateSiteBytes[kSoloValidateSiteSteal] = {
    0x83, 0x7D, 0xDC, 0x02, 0x7C, 0x1D, 0x83, 0xF9, 0x02, 0x7C, 0x18
};
const unsigned kSoloValidateResumeVa = 0x0041A746u;
const unsigned char kSoloValidateResumeBytes[8] = {
    0x83, 0x4D, 0xFC, 0xFF, 0x8D, 0x45, 0xC8, 0x50
};
const unsigned kSoloValidateFailVa = 0x0041A75Eu;
const unsigned char kSoloValidateFailBytes[5] = { 0x68, 0x20, 0x98, 0x08, 0x01 };
const unsigned kSoloValidateCallReturnVa = 0x0045BA3Fu;
const unsigned kSoloValidateEarlyReturnVa = 0x0041A26Du;
const unsigned kSoloValidateEarlyParentVa = 0x004468F5u;
const unsigned char kSoloValidateStartCallBytes[5] = { 0xE8, 0x32, 0xE8, 0xFB, 0xFF };
const unsigned kGameInfoSlotBeginOffset = 0x810u;
const unsigned kGameInfoSlotCountOffset = 0x814u;
const unsigned kGameInfoSlotStride = 0xA8u;
const unsigned kGameInfoSlotCountExpected = 8u;
const unsigned kGameInfoPlayerTypeOffset = 0u;
const unsigned kNativePlayerHost = 0u;
const unsigned kNativePlayerComputer = 1u;
const unsigned kNativePlayerOpenA = 7u;
const unsigned kNativePlayerOpenB = 8u;

// After the reader rejects a 4-byte UTF-16 count header, its 26-byte native
// payload decoder needs the paired cursor/key correction at this window.
const unsigned kHostRaceReaderSiteVa = 0x00446B0Eu;
const unsigned kHostRaceReaderSiteSteal = 5u;
const unsigned char kHostRaceReaderSiteBytes[kHostRaceReaderSiteSteal] = { 0x8B, 0xC3, 0x8D, 0x7D, 0xAC };
const unsigned kHostRaceReaderResumeVa = 0x00446B13u;
const unsigned char kHostRaceReaderResumeBytes[5] = { 0xAB, 0xAB, 0xAB, 0x66, 0xAB };
const unsigned kHostRaceHeaderCallVa = 0x00446B09u;
const unsigned char kHostRaceHeaderCallBytes[5] = { 0xE8, 0xF9, 0xF1, 0xFF, 0xFF };
const unsigned kHostRacePayloadCallVa = 0x00446B29u;
const unsigned char kHostRacePayloadCallBytes[5] = { 0xE8, 0x47, 0xF3, 0xFF, 0xFF };
const unsigned kHostRaceResolverKeyLoadVa = 0x00446B3Eu;
const unsigned char kHostRaceResolverKeyLoadBytes[3] = { 0x8B, 0x46, 0x70 };
const unsigned kHostRaceResolverCallVa = 0x00446B41u;
const unsigned char kHostRaceResolverCallBytes[5] = { 0xE8, 0x3A, 0x71, 0x39, 0x00 };
const unsigned kHostRaceFrameTableBeginOffset = 0xF0u;   // [EBP-0xF0], current decoder table
const unsigned kHostRaceFrameTableCountOffset = 0xE8u;   // [EBP-0xE8], row count
const unsigned kHostRaceFrameContextOffset = 0x38u;       // [EBP-0x38]
const unsigned kHostRaceContextBufferOffset = 0x04u;
const unsigned kHostRaceContextCursorOffset = 0x08u;
const unsigned kHostRaceReaderObjectBackingOffset = 0x00u;
const unsigned kHostRaceReaderObjectCapacityOffset = 0x04u;
const unsigned kHostRaceReaderObjectLengthOffset = 0x08u;
const unsigned kHostRaceRowBufferOffset = 0x84u;
const unsigned kHostRaceReaderLength = 0x22u;
const unsigned kHostRaceReaderOldCursor = 4u;
const unsigned kHostRaceReaderNewCursor = 8u;
const unsigned char kHostRaceReaderPrefix[8] = { 0x04, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00 };
const unsigned kHostRaceArgOffset = 8u;
const unsigned kHostRaceRequiredArg = 1u;
const unsigned kHostRaceMaxRows = 8u;
const unsigned kHostRaceMaxRaceGroups = 64u;
const unsigned kHostRaceMaxSelectionEntries = 64u;
const unsigned kHostRaceStringCapacity = 512u;
const unsigned kHostRaceBuilderFrameRowsOffset = 0x1E8u; // {begin, ..., count} at EBP-1E8
const unsigned kHostRaceBuilderFrameIndexOffset = 0x20u;
const unsigned kHostRaceBuilderRowStride = 0xC8u;
const unsigned kHostRaceBuilderRowKindOffset = 0x00u;
const unsigned kHostRaceBuilderRowUidLoOffset = 0x08u;
const unsigned kHostRaceBuilderRowUidHiOffset = 0x0Cu;
const unsigned kHostRaceBuilderRaceKeyOffset = 0x70u;
const unsigned kHostRaceBuilderHumanKind = 0u;
const unsigned kHostRaceRaceInvalidId = 0xFFu;
const unsigned kHostRaceReaderPostLoopArg = 7u;
const unsigned kHostRaceReaderFrameLoopCountOffset = 0x1Cu;
const unsigned kHostRaceReaderFrameLoopIndexOffset = 0x18u;
const char* const kHostRaceCanonicalHeroBlueprints[kRaceCount] = {
    "sbps\\core\\race_eldar\\survive\\farseer_hero",
    "sbps\\core\\race_ork\\survive\\mekboy_hero",
    "sbps\\core\\race_marine\\survive\\tactical_marine_hero",
    "sbps\\core\\race_tyranid\\survive\\hive_tyrant_hero",
    "sbps\\core\\race_chaos\\survive\\chaos_sorcerer_hero",
    "sbps\\core\\race_imperial_guard\\survive\\ig_commander_hero",
    "sbps\\core\\race_tau\\survive\\commander_hero",
    "sbps\\core\\race_necron\\survive\\necron_overlord_hero",
};
// The AI diagnostic records only the native three-row party window. The full
// eight-slot mission table is separate and is never enumerated or modified here.
const unsigned kHostRaceAiCensusMaxRows = 3u;
const unsigned kHostRaceAiCensusMaxGenerations = 2u;
const unsigned kHostRaceAiCensusMaxCallbacksPerSource = 8u;
const unsigned kHostRaceNativeRaceIdFromNameVa = 0x007A0210u; // name at [ESP+4], ret 4
const unsigned kHostRaceNativeRaceNameFromIdVa = 0x007A02C0u; // id in EAX, canonical name in EAX

// The builder compares this exact whole instruction before taking its default-race arm.
// The separate restore site runs after both native A+0x70 consumers have populated the
// GameInfo race name and race index.
const unsigned kHostRaceRaceBeforeSiteVa = 0x0044680Cu;
const unsigned kHostRaceRaceBeforeSiteSteal = 7u;
const unsigned char kHostRaceRaceBeforeSiteBytes[7] = { 0x81, 0x7B, 0x70, 0xFF, 0x00, 0x00, 0x00 };
const unsigned kHostRaceRaceBeforeResumeVa = 0x00446813u;
const unsigned kHostRaceRaceRestoreSiteVa = 0x00446879u;
const unsigned kHostRaceRaceRestoreSiteSteal = 7u;
const unsigned char kHostRaceRaceRestoreSiteBytes[7] = { 0xC6, 0x86, 0xA0, 0x00, 0x00, 0x00, 0x01 };
const unsigned kHostRaceRaceRestoreResumeVa = 0x00446880u;
const unsigned kHostRaceRacePublishNameConsumerVa = 0x00446852u;
const unsigned char kHostRaceRacePublishNameConsumerBytes[8] = {
    0x8B, 0x43, 0x70, 0xE8, 0x66, 0x9A, 0x35, 0x00
};
const unsigned kHostRaceRacePublishIndexConsumerVa = 0x00446865u;
const unsigned char kHostRaceRacePublishIndexConsumerBytes[6] = { 0x8B, 0x43, 0x70, 0x89, 0x46, 0x28 };
const unsigned char kHostRaceNativeRaceIdFromNameBytes[12] = {
    0x53, 0x8B, 0x1D, 0x30, 0x81, 0xF8, 0x00, 0x55, 0x8B, 0x6C, 0x24, 0x0C
};
const unsigned char kHostRaceNativeRaceNameFromIdBytes[12] = {
    0x50, 0xE8, 0x8A, 0xFE, 0xFF, 0xFF, 0x50, 0x6A, 0x04, 0xFF, 0x15, 0x30
};

// In frozen local SOLO, use the current builder table as the owner source only
// when exactly one row has a non-unset PlayerUID. host registration's party-roster
// +0x130/+0x134 is the MatchInternal/session UID domain, not this table's UID.
const unsigned kHostRaceUnsetUid = 0xFFFFFFFFu;

const unsigned kHostRaceSelectionManagerGlobal = 0x0133567Cu;
const unsigned kHostRaceSelectionManagerReadyOffset = 0x0Cu;
const unsigned kHostRaceSelectionVectorOffset = 0x10u;
const unsigned kHostRaceSelectionCurrentOffset = 0x0Cu;
const unsigned kHostRacePbgGroupSetIat = 0x00F88130u;
const unsigned kHostRacePbgGroupCountIat = 0x00F880B4u;
const unsigned kHostRacePbgGetGroupIat = 0x00F88134u;
const unsigned kHostRacePbgGetFilenameIat = 0x00F88128u;
const unsigned kHostRaceGetRaceBagVa = 0x00412511u;
const unsigned kHostRaceNativeResolverVa = 0x007DDC80u;

// The option vector: header {begin, end, capacity} at +0xD60/+0xD64/+0xD68, 8-byte
// `{id, value}` pairs. Proven by the validator's own code - `0x0041B9EA 8D 83 60 0D 00
// 00 lea eax,[ebx+0xd60]` with `ebx = [ebp+8]` (arg1 = GameInfo), `0x0041B9F0 8B 78 04
// mov edi,[eax+4]` / `0x0041B9F3 2B 38 sub edi,[eax]` / `0x0041B9F5 C1 FF 03 sar edi,3`
// (count = (end-begin)/8), and by the accessor `0x0041B238` (`+0xD64` end, `+0xD60`
// begin, `begin + i*8`). The engine's own advance is `0x0041B2CB add dword ptr
// [ecx+4],8` in this vector's `push_back`, so `end -= 8` is its exact inverse and
// nothing is freed.
const unsigned kOptionVecOffset = 0xD60u;         // begin
const unsigned kOptionEndOffset = 0xD64u;         // end   (what the module decrements)
const unsigned kOptionCapOffset = 0xD68u;         // capacity (read by the engine only)
const unsigned kOptionStride    = 8u;             // {id, value}
const unsigned kOptionHeaderSize = 12u;           // the three words the header owns
const unsigned kMatyId          = 0x4D415459u;    // "MATY", packed MSB-first
const unsigned kOptionCountMax  = 64u;            // the sane bound on (end-begin)/8

// The Last Stand option block the engine's own builder creates
// (`0x010855FC = { VPTK, SLOC, RSST }` plus `MATY` at `0x00447959`). They are logged as
// a FINDING when one of them is already missing from `GameInfo+0xD60` - the builder's
// `count-1` copy (`0x004463DD`-`0x00446408`) removes its LAST pair, so a source block
// that does not end at the vector's end loses some other pair instead. Nothing is ever
// re-added: this module removes the pair the engine refuses and writes nothing else.
const unsigned kLsOptionIds[3] = { 0x5650544BU, 0x534C4F43U, 0x52535354U };  // VPTK SLOC RSST

// --- structural anchors of the SECOND path (install-time, fail closed) -------
// They are what makes the second site's change meaningful: the call's argument really
// is the GameInfo (the four StartGame instructions below), the vector really is at
// +0xD60 of it (the validator's own prologue), and the validator really is the engine's
// own unmodified one (its rejection store). The last three pin the ORDERING proof:
// the row site < the builder's option copy < the mod-validator call.
const unsigned kStartGameRootLoadVa = 0x0045B9F4u;      // mov eax,[0x01335A78]
const unsigned char kStartGameRootLoadBytes[5] = { 0xA1, 0x78, 0x5A, 0x33, 0x01 };
const unsigned kStartGameGiLeaVa = 0x0045B9FCu;         // lea edi,[eax+0x118]
const unsigned char kStartGameGiLeaBytes[6] = { 0x8D, 0xB8, 0x18, 0x01, 0x00, 0x00 };
const unsigned kStartGameGiStoreVa = 0x0045BA02u;       // mov [ebp-4],edi
const unsigned char kStartGameGiStoreBytes[3] = { 0x89, 0x7D, 0xFC };
const unsigned kStartGameArgPushVa = 0x0045BA6Cu;       // push dword ptr [ebp-4]  (arg1)
const unsigned char kStartGameArgPushBytes[3] = { 0xFF, 0x75, 0xFC };
const unsigned kModValidateEntryVa = 0x0041B9DCu;       // push ebp / mov ebp,esp
const unsigned char kModValidateEntryBytes[3] = { 0x55, 0x8B, 0xEC };
const unsigned kModValidateVecLeaVa = 0x0041B9EAu;      // lea eax,[ebx+0xd60], ebx = arg1
const unsigned char kModValidateVecLeaBytes[6] = { 0x8D, 0x83, 0x60, 0x0D, 0x00, 0x00 };
const unsigned kModValidateRejectVa = 0x0041BA7Fu;      // mov dword ptr [eax],0x10 (16)
const unsigned char kModValidateRejectBytes[6] = { 0xC7, 0x00, 0x10, 0x00, 0x00, 0x00 };
const unsigned kModValidateRetVa = 0x0041BA6Du;         // ret 8 (two stack arguments)
const unsigned char kModValidateRetBytes[3] = { 0xC2, 0x08, 0x00 };
const unsigned kBuilderOptionCopyVa = 0x004463EFu;      // the count-1 option copy loop head
const unsigned char kBuilderOptionCopyBytes[6] = { 0x8B, 0x85, 0x40, 0xFF, 0xFF, 0xFF };

// --- the second emitted stub -------------------------------------------------
//   off  0  9c                pushfd
//   off  1  60                pushad
//   off  2  ff 35 <root>      push dword ptr [0x01335A78] ; arg2 = *(0x01335A78), the
//                                                         ;   engine's own manager root
//   off  8  ff 74 24 28       push dword ptr [esp+0x28]   ; arg1 = the CALL's own arg1
//                                                         ;   (GameInfo), read out of the
//                                                         ;   stack the engine built
//   off 12  b8 <handler>      mov eax, SlMatyHandler
//   off 17  ff d0             call eax
//   off 19  83 c4 08          add esp, 8                  ; the TWO arguments
//   off 22  61                popad
//   off 23  9d                popfd
//   off 24  e8 <rel32>        call 0x0041B9DC             ; the STOLEN instruction, replayed
//   off 29  e9 <rel32>        jmp  0x0045BA74             ; the resume
//   total 34 bytes, three rel32-sized fields: the root operand (offset 4), the replayed
//   call's field (25) and the resume's (30).
//
// After pushfd/pushad and one extra push, the intercepted GameInfo argument
// is at [esp+0x28]. The stub also passes the pinned manager global so the
// handler can require gi == root + 0x118.
const unsigned kMatyStubLength = 34u;
const unsigned kMatyStubOffRootPush    = 2u;    // ff 35 <imm32>
const unsigned kMatyStubOffRootOperand = 4u;    // ... the absolute address itself
const unsigned kMatyStubOffArgPush     = 8u;    // ff 74 24 28
const unsigned kMatyStubOffArgDisp     = 11u;   // ... the disp8 byte itself
const unsigned kMatyStubArgDisp        = 0x28u; // = 0x24 (the call's arg1) + 4 (the root push)
const unsigned kMatyStubOffCall        = 17u;   // call eax
const unsigned kMatyStubOffAddEsp      = 19u;
const unsigned kMatyStubArgBytes       = 8u;    // TWO cdecl arguments
const unsigned kMatyStubOffPopad       = 22u;
const unsigned kMatyStubOffPopfd       = 23u;
const unsigned kMatyStubOffReplay      = 24u;   // e8 rel32 (the stolen call)
const unsigned kMatyStubOffReplayField = 25u;
const unsigned kMatyStubOffJmpResume   = 29u;   // e9 rel32 (the resume)
const unsigned kMatyStubOffJmpField    = 30u;

// Ascending addresses in the pushad block are EDI, ESI, EBP, saved ESP,
// EBX, EDX, ECX, EAX. The stub restores them with popad/popfd.
const unsigned kIdxEdi = 0u, kIdxEsi = 1u, kIdxEbp = 2u, kIdxEsp = 3u,
               kIdxEbx = 4u, kIdxEdx = 5u, kIdxEcx = 6u, kIdxEax = 7u;
const unsigned kIdxCheckEsiExpected = 1u;
const unsigned kIdxCheckEaxExpected = 7u;

// --- the synthetic frame the self-tests build ------------------------------
// The handler reads [frame+8], [frame-0x1E8] and [frame-0x1E0], and the stub's replay
// writes [frame-0x14], so the block is 0x400 bytes with the frame at block+0x200:
// every one of those slots lands inside it.
const unsigned kTestBlockFrameOff = 0x200u;

// ===========================================================================
// 2. tiny helpers
// ===========================================================================
// Guarded reads: the page is checked first (VirtualQuery), then read directly. GCC on
// this target has no __try/__except, and this is the same discipline the project's
// other modules use: never read an address whose mapping has not been verified.
bool PageCovers(unsigned va, unsigned len) {
    return lss::dow2::native_memory::PageCovers(va, len);
}

// The same question for a region this module is about to WRITE. Readability is not
// enough: a committed PAGE_READONLY mapping passes PageCovers and would fault on the
// first store, so the write path asks for a writable protection as well and refuses
// (logging the guard) instead of taking the process down.
bool PageWritable(unsigned va, unsigned len) {
    return lss::dow2::native_memory::PageWritable(va, len);
}

bool ReadU32(unsigned va, unsigned* out) {
    return lss::dow2::native_memory::ReadU32(va, out);
}

bool ReadU8(unsigned va, unsigned char* out) {
    return lss::dow2::native_memory::ReadU8(va, out);
}

// One hexadecimal line for a byte window, written into the caller's buffer, so a
// refusal says WHAT it read and not only that it read something unexpected.
void HexLine(unsigned va, unsigned len, char* out, unsigned cap) {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!lss::runtime::LastStandDiagnostics().ShouldLog()) {
        if (out && cap) out[0] = '\0';
        return;
    }
#endif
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
// 3. the decision rules (pure, so the self-test can walk every path)
// ===========================================================================
// Guard codes: every refusal names itself in the log AND in a counter.
//
// The guarded team clamp normalizes out-of-range teams in the checked span.
enum SlCode {
    kSlOk = 0,
    kSlRefuseNoFrame,                  // no frame pointer, or [frame+8] unreadable
    kSlRefuseArgUnsupported,           // the argument is neither population pass (0 or 1)
    kSlRefuseCountUnreadable,          // [frame-0x1E8]/[frame-0x1E0] unreadable
    kSlRefuseCountRange,               // count < 1 or count > kMaxRows
    kSlRefuseTableNull,                // the table's begin pointer is null
    kSlRefuseTableUnreadable,          // the whole span is not one committed readable region
    kSlRefuseTableUnwritable,          // ... or it is readable but not writable
    kSlRefuseNoPlaceholder,            // no kind 0 / uid -1:-1 row
    kSlRefuseOccupiedNotOne            // zero, or two or more, occupied rows
};

const char* CodeName(int code) {
    switch (code) {
    case kSlOk:                            return "ok";
    case kSlRefuseNoFrame:                 return "no_frame";
    case kSlRefuseArgUnsupported:          return "arg_unsupported";
    case kSlRefuseCountUnreadable:         return "count_unreadable";
    case kSlRefuseCountRange:              return "count_range";
    case kSlRefuseTableNull:               return "table_null";
    case kSlRefuseTableUnreadable:         return "table_unreadable";
    case kSlRefuseTableUnwritable:         return "table_unwritable";
    case kSlRefuseNoPlaceholder:           return "no_placeholder";
    case kSlRefuseOccupiedNotOne:          return "occupied_not_one";
    default:                               return "unknown";
    }
}

// The argument rule: the module acts for the TWO population passes whose `Validate`
// result the start path consumes (0 = the host start, 1 = the dispatcher) and for
// nothing else. The refusal name was `arg_not_zero` while only the host start was in
// scope; the condition - and the name - follow the decision to cover both passes.
int DecideArg(unsigned arg) {
    if (arg == kHostStartArg) return kSlOk;
    if (arg == kDispatcherArg) return kSlOk;
    return kSlRefuseArgUnsupported;
}

// The row rule: everything it needs is a value, so every path is testable without a
// game and without memory. Returns kSlOk and fills row/team (plus whether the OCCUPIED
// row's team must be normalised), or the first guard that fails. NO STORE HAPPENS
// ANYWHERE NEAR THIS FUNCTION - the caller stores.
//
// It does NOT take a "third countable row on a bad team" count any more: that state used
// to be the `occupied_team_unsupported` refusal, and it is now normalised by the clamp
// (DecideTeamClamp below), which the caller applies to every row this rule does not name.
int DecideRowsForExpected(unsigned count, unsigned occupiedCount, unsigned expectedOccupied,
                          unsigned placeholderIdx, unsigned occupiedTeam,
                          unsigned* outRow, unsigned* outTeam, unsigned* outNormalizeOccupied) {
    if (count < 1u || count > kMaxRows) return kSlRefuseCountRange;
    if (placeholderIdx == kNoPlaceholder || placeholderIdx >= count) return kSlRefuseNoPlaceholder;
    if (occupiedCount != expectedOccupied) return kSlRefuseOccupiedNotOne;
    if (occupiedTeam > kMaxOccupiedTeam) {
        if (outNormalizeOccupied) *outNormalizeOccupied = 1u;
        if (outRow) *outRow = placeholderIdx;
        if (outTeam) *outTeam = kCanonicalTeam + 1u;
        return kSlOk;
    }
    if (outNormalizeOccupied) *outNormalizeOccupied = 0u;
    if (outRow) *outRow = placeholderIdx;
    if (outTeam) *outTeam = (occupiedTeam == 1u) ? 0u : 1u;
    return kSlOk;
}

int DecideRows(unsigned count, unsigned occupiedCount, unsigned placeholderIdx,
               unsigned occupiedTeam,
               unsigned* outRow, unsigned* outTeam, unsigned* outNormalizeOccupied) {
    return DecideRowsForExpected(count, occupiedCount, 1u, placeholderIdx, occupiedTeam,
                                 outRow, outTeam, outNormalizeOccupied);
}

// THE TEAM CLAMP, as a pure rule. The builder's per-row loop indexes a TWO-dword
// histogram at [ebp-0x3C]/[ebp-0x38] with the row's own team and stores the result at
// [ebp-0x40] - the loop's bound - when that team is -1 (0x00446517 -> 0x0044651E, the
// exit test at 0x0044689C). A team outside {0,1} therefore reaches memory the histogram
// does not own, so no row may keep one.
//
// Returns 1 and the value to write when the row's team IS outside {0,1}, and 0 - writing
// nothing at all - when it is already inside. That is what makes an already-legal table
// come out byte-for-byte untouched: the clamp's only write is the out-of-range case.
int DecideTeamClamp(unsigned team, unsigned* outValue) {
    if (team <= kMaxOccupiedTeam) return 0;      // 0 or 1: one of the two cells hist[] owns
    if (outValue) *outValue = kClampedTeam;
    return 1;
}

// The uid test the ENGINE uses (0x004466F2-0x004466F8): a pair is SET unless
// (lo & hi) == 0xFFFFFFFF.
bool UidPairSet(unsigned lo, unsigned hi) {
    return (lo & hi) != kUnset;
}

// The placeholder test this module uses: the engine's own ctor shape, both dwords
// exactly -1 (0x005375B9/0x005375BC).
bool IsPlaceholder(unsigned kind, unsigned lo, unsigned hi) {
    return kind == kKindPlaceholder && lo == kUnset && hi == kUnset;
}

// The kinds whose arm writes a COUNTED playerType, so that the row they belong to
// reaches the engine's team bound check with its own team:
//   kind 2 -> 0x004466DF `mov dword ptr [esi],eax` with 1 or 4
//   kind 3/4/5 -> 0x0044678C with 3, or 2/5 (0x0044677D)
// (kind 1 goes to 0x00446896 and is skipped; kind 0 with an unset uid writes the
// diverted 8 and never reaches the team bound.)
bool IsCountableKind(unsigned kind) {
    return kind == 2u || kind == 3u || kind == 4u || kind == 5u;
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
#if !defined(LSS_UNIFIED_RUNTIME)
    char dll[MAX_PATH];
    if (!ModuleDirOf(dll, sizeof(dll))) return;
    // THE CANDIDATE ORDER AND THE FILE NAMING ARE UNCHANGED: one candidate, built from this module's
    // own directory - `<dll dir>\start_slots_logs\start_slots-<pid>.log`.
    char cand[MAX_PATH + 64];
    wsprintfA(cand, "%s\\start_slots_logs\\start_slots-%lu.log", dll, (unsigned long)GetCurrentProcessId());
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

// Bound formatting and explicitly terminate the line buffer; msvcrt
// _vsnprintf may omit a terminator after truncation.
#if defined(LSS_UNIFIED_RUNTIME)
void LogToRuntime(const char* fmt, ...) {
    char line[1024];
    va_list ap; va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LobbyStartSlots,
        line, (unsigned)length);
}
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[1024];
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
// 5. counters
// ===========================================================================
// They exist so a run can tell the very different reasons for "nothing happened"
// apart: the handler was never reached, the argument was the second pass, the table
// was not there, a guard refused (which one), or the fix-up was applied.
unsigned g_sites = 0, g_fixes = 0, g_refused = 0;
unsigned g_guardCalls = 0;
unsigned g_refuseNoFrame = 0, g_refuseArgUnsupported = 0, g_refuseCountUnreadable = 0,
         g_refuseCountRange = 0, g_refuseTableNull = 0, g_refuseTableUnreadable = 0,
         g_refuseTableUnwritable = 0, g_refuseNoPlaceholder = 0,
         g_refuseOccupiedNotOne = 0;
unsigned g_arg0 = 0, g_arg1 = 0, g_argOther = 0;
unsigned g_countOk = 0, g_countBad = 0;
unsigned g_occupied0 = 0, g_occupied1 = 0, g_occupiedN = 0;
unsigned g_placeholderFound = 0;
unsigned g_team0 = 0, g_team1 = 0;
// How often the OCCUPIED row's out-of-range team had to be normalised to 0, and how many
// times the TEAM CLAMP rewrote a row's +0x68 (one dword per out-of-range row that is
// neither the occupied row nor the placeholder).
unsigned g_teamNormalized = 0, g_teamClamped = 0;
// Count third countable rows with out-of-range teams for diagnostics.
unsigned g_spareOffRange = 0;
unsigned g_bytesWritten = 0;
// Product mutation callbacks require a valid frozen-local session snapshot;
// the legacy comparison configuration retains its own default behavior.
const char* kProductConfigRelPath = "lss\\start_slots_config.ini";
unsigned g_productSessionRequired = 0u;
const char* g_productSessionSource = "unset";
unsigned g_productSessionHeld = 0u;
bool g_productSessionTestOverride = false;
volatile LONG g_soloOpenPlaceholderGeneration = 0;
// The host-start pass creates the token; one successful dispatcher pass may
// carry it once into the paired native validation. This state never authorizes
// a dispatcher pass on its own.
volatile LONG g_soloOpenPlaceholderDispatcherCarry = 0;
unsigned g_soloValidateSites = 0u;
unsigned g_soloValidateAllowed = 0u;
unsigned g_soloValidateDenied = 0u;
volatile LONG g_soloValidateContextQueryId = 0;
// How many times Install() refused to touch anything. The self-test host reads this
// through SlRefusals() to prove the module fails closed off-target.
unsigned g_refusals = 0;
// Declared here because the end-of-run summary reads it; defined with the patch
// machinery below.
bool g_installed = false;
// ... and the SECOND site's own installed flag, for the same reason: the summary must be
// able to tell "the MATY hook was never installed" from "it was installed and never
// reached".
bool g_matyInstalled = false;

// The product carrier is read once during attach. The provider itself is queried at every
// callback so editable selections can remain native until the Start boundary and VANILLA
// never borrows a prior match's permission.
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
    memcpy(out, dll, rootLen);
    out[rootLen] = '\0';
    lstrcatA(out, kProductConfigRelPath);
    return true;
}

void LoadProductSessionConfig() {
#if defined(LSS_UNIFIED_RUNTIME)
    g_productSessionRequired = 1u;
    g_productSessionSource = "unified_runtime";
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

bool ReadProductSessionSnapshot(LssSessionStateV1* out, const char** reason) {
    LssSessionStateV1 local;
    LssSessionStateV1* target = out ? out : &local;
    memset(target, 0, sizeof(*target));
    if (g_productSessionRequired == 0u)
        return LssProductSessionDecisionV1(0u, 0, target, reason) != 0;
    const char* providerReason = 0;
    LssSessionStateProviderLeaseV1 providerLease;
    LssQuerySessionStateV1Fn query = g_productSessionTestOverride
        ? &LssProductSessionFakeQueryV1 : providerLease.Find(&providerReason);
    if (!query) {
        if (reason) *reason = providerReason;
        return false;
    }
    return LssProductSessionDecisionV1(g_productSessionRequired, query, target, reason) != 0;
}

bool ProductSessionAllowsWrites(const char** reason) {
    return ReadProductSessionSnapshot(0, reason);
}

bool IsFrozenLocalSolo(const LssSessionStateV1* state) {
    return g_productSessionRequired == 1u && state &&
           state->abi_version == LSS_SESSION_STATE_ABI_V1 &&
           state->struct_size >= (LssU32)sizeof(*state) &&
           state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
           state->global_mode == LSS_MODE_SOLO && state->generation != 0u &&
           state->generation == state->freeze_generation &&
           (state->validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) ==
               (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID) &&
           LssProductSessionSnapshotShapeValidV1(state);
}

bool IsFrozenTwoHumanOpenAi(const LssSessionStateV1* state) {
    return g_productSessionRequired == 1u && state &&
           state->abi_version == LSS_SESSION_STATE_ABI_V1 &&
           state->struct_size >= (LssU32)sizeof(*state) &&
           state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
           state->global_mode == LSS_MODE_AI && state->generation != 0u &&
           state->generation == state->freeze_generation &&
           state->slots[0].kind == LSS_SLOT_HUMAN &&
           (state->validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) ==
               (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID) &&
           LssProductSessionSnapshotShapeValidV1(state);
}

bool IsFrozenTwoHumanNoAi(const LssSessionStateV1* state) {
    return IsFrozenTwoHumanOpenAi(state) && state->slots[1].kind == LSS_SLOT_EMPTY;
}

bool IsFrozenThreeHumanOpenAi(const LssSessionStateV1* state) {
    return IsFrozenTwoHumanOpenAi(state) && state->slots[1].kind == LSS_SLOT_HUMAN;
}

bool IsFrozenLocalHostRace(const LssSessionStateV1* state) {
    if (IsFrozenLocalSolo(state)) return true;
    return g_productSessionRequired == 1u && state &&
           state->abi_version == LSS_SESSION_STATE_ABI_V1 &&
           state->struct_size >= (LssU32)sizeof(*state) &&
           state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
           state->global_mode == LSS_MODE_AI && state->generation != 0u &&
           state->generation == state->freeze_generation &&
           (state->validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) ==
               (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID) &&
           LssProductSessionSnapshotShapeValidV1(state);
}

const char* ValidateCallerContextFailureName(unsigned failure) {
    switch (failure) {
    case LSS_VALIDATE_CONTEXT_FAIL_NONE: return "none";
    case LSS_VALIDATE_CONTEXT_FAIL_TLS_UNAVAILABLE: return "validate_context_tls_unavailable";
    case LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_MISSING: return "validate_context_missing";
    case LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_UNREADABLE: return "validate_context_unreadable";
    case LSS_VALIDATE_CONTEXT_FAIL_MAGIC_MISMATCH: return "validate_context_magic_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_ABI_MISMATCH: return "validate_context_abi_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_SIZE_MISMATCH: return "validate_context_size_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_INACTIVE: return "validate_context_inactive";
    case LSS_VALIDATE_CONTEXT_FAIL_FRAME_INVALID: return "validate_context_frame_invalid";
    case LSS_VALIDATE_CONTEXT_FAIL_BODY_MISSING: return "validate_context_body_missing";
    case LSS_VALIDATE_CONTEXT_FAIL_BODY_MISMATCH: return "validate_context_body_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_THREAD_MISMATCH: return "validate_context_thread_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_GAMEINFO_MISMATCH: return "validate_context_gameinfo_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_STRICT_MISMATCH: return "validate_context_strict_mismatch";
    case LSS_VALIDATE_CONTEXT_FAIL_OUTCODE_MISMATCH: return "validate_context_outcode_mismatch";
    default: return "validate_context_unknown_failure";
    }
}

bool ValidateCallerDiagnostic(const LssValidateCallerContextDiagV2* evidence,
                                      unsigned gameInfo, unsigned strictTeams,
                                      unsigned outCode, unsigned queryId,
                                      unsigned currentThreadId) {
    return evidence &&
        evidence->abi_version == LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V2 &&
        evidence->struct_size == (unsigned)sizeof(*evidence) &&
        evidence->query_id == queryId &&
        evidence->query_thread_id == currentThreadId &&
        evidence->query_game_info == gameInfo &&
        evidence->query_strict_teams == strictTeams &&
        evidence->query_out_code == outCode &&
        evidence->query_result == 1u &&
        evidence->failure_code == LSS_VALIDATE_CONTEXT_FAIL_NONE &&
        evidence->tls_index != 0xFFFFFFFFu && evidence->tls_available == 1u &&
        evidence->context_present == 1u && evidence->context_readable == 1u &&
        evidence->context_magic == LSS_VALIDATE_CALLER_CONTEXT_MAGIC_V1 &&
        evidence->context_abi_version == LSS_VALIDATE_CALLER_CONTEXT_ABI_V1 &&
        evidence->context_struct_size == (unsigned)sizeof(LssValidateCallerContextV1) &&
        evidence->context_thread_id == currentThreadId &&
        evidence->context_active == 1u && evidence->context_frame_valid == 1u &&
        evidence->context_native_caller != 0u &&
        evidence->context_body != 0u && evidence->context_body == evidence->current_body &&
        evidence->context_game_info == gameInfo &&
        evidence->context_strict_teams == strictTeams &&
        evidence->context_out_code == outCode &&
        ((evidence->context_native_caller == kSoloValidateEarlyReturnVa &&
          evidence->context_wrapper_caller == kSoloValidateEarlyParentVa &&
          evidence->context_wrapper_caller_verified == 1u) ||
         (evidence->context_native_caller != kSoloValidateEarlyReturnVa &&
          evidence->context_wrapper_caller == 0u &&
          evidence->context_wrapper_caller_verified == 0u));
}

bool ReadValidateCallerContext(unsigned gameInfo, unsigned strictTeams,
                                unsigned outCode, unsigned queryId,
                                unsigned* nativeCaller, const char** reason,
                                LssValidateCallerContextDiagV2* evidence) {
    if (nativeCaller) *nativeCaller = 0u;
    if (reason) *reason = "game_state_provider_missing";
    if (evidence) {
        memset(evidence, 0, sizeof(*evidence));
        evidence->abi_version = LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V2;
        evidence->struct_size = (unsigned)sizeof(*evidence);
        evidence->query_id = queryId;
        evidence->query_thread_id = GetCurrentThreadId();
        evidence->query_game_info = gameInfo;
        evidence->query_strict_teams = strictTeams;
        evidence->query_out_code = outCode;
    }
    if (!nativeCaller || !reason || !evidence) return false;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::GameStateProviderLease gameState;
    if (!gameState.available()) return false;
    LssQueryValidateCallerContextDiagV2Fn query = gameState.providers().query_validate_diag_v2;
#else
    HMODULE gameState = GetModuleHandleA("LSS.dll");
    if (!gameState) return false;
    LssQueryValidateCallerContextDiagV2Fn query = (LssQueryValidateCallerContextDiagV2Fn)
        GetProcAddress(gameState, LSS_VALIDATE_CALLER_CONTEXT_DIAG_EXPORT_V2);
#endif
    if (!query) {
        *reason = "validate_context_export_missing";
        return false;
    }
    const int queryOk = query((void*)(ULONG_PTR)gameInfo, (int)strictTeams,
                              (int*)(ULONG_PTR)outCode, queryId, evidence);
    if (!queryOk) {
        *reason = evidence->failure_code ?
            ValidateCallerContextFailureName(evidence->failure_code) :
            "validate_context_query_failed";
        return false;
    }
    if (!ValidateCallerDiagnostic(evidence, gameInfo, strictTeams, outCode,
                                          queryId, GetCurrentThreadId())) {
        *reason = "validate_context_diagnostic_record_invalid";
        return false;
    }
    *nativeCaller = evidence->context_native_caller;
    *reason = "validate_context_ready";
    return true;
}

struct SoloValidateFacts {
    unsigned caller;
    unsigned nativeCaller;
    unsigned frame;
    unsigned frameThreadId;
    unsigned frameCursor;
    unsigned frameGameInfo;
    unsigned frameStrictTeams;
    unsigned frameOutCode;
    unsigned queryId;
    unsigned queryResult;
    unsigned gameInfo;
    unsigned strictTeams;
    unsigned occupancy;
    unsigned teamCount;
    unsigned slotBegin;
    unsigned slotCount;
    unsigned hostRows;
    unsigned otherCountedRows;
    unsigned openRows;
    unsigned generation;
    const char* callerContext;
    const char* reason;
    LssValidateCallerContextDiagV2 callerDiagnostic;
};

typedef bool (*SoloReadDwordFn)(unsigned, unsigned*);
typedef bool (*SoloValidateCallerQueryFn)(unsigned, unsigned, unsigned,
                                          unsigned, unsigned*, const char**,
                                          LssValidateCallerContextDiagV2*);

struct SoloNativeCensus {
    unsigned slotBegin;
    unsigned slotCount;
    unsigned hostRows;
    unsigned openRows;
    unsigned otherCountedRows;
    unsigned playerTypes[kGameInfoSlotCountExpected];
    const char* reason;
};

// Two bounded row snapshots bracketed by three header reads. This is not a wait
// loop: any header movement, row-type movement, or unreadable field refuses the
// exception immediately. The callback seam lets the synthetic check exercise the
// same census decisions without dereferencing engine addresses.
bool ReadStableNativeCensus(unsigned gameInfo, SoloReadDwordFn readDword,
                            SoloNativeCensus* census) {
    SoloNativeCensus c;
    memset(&c, 0, sizeof(c));
    c.reason = "gameinfo_header_unreadable";
    if (!gameInfo || gameInfo > 0xFFFFF7E8u || !readDword || !census) {
        if (census) { c.reason = "gameinfo_header_unreadable"; *census = c; }
        return false;
    }
    unsigned begin1 = 0u, count1 = 0u, begin2 = 0u, count2 = 0u;
    unsigned begin3 = 0u, count3 = 0u;
    if (!readDword(gameInfo + kGameInfoSlotBeginOffset, &begin1) ||
        !readDword(gameInfo + kGameInfoSlotCountOffset, &count1)) {
        *census = c;
        return false;
    }
    c.slotBegin = begin1;
    c.slotCount = count1;
    if (count1 != kGameInfoSlotCountExpected) {
        c.reason = "slot_count_unexpected";
        *census = c;
        return false;
    }
    const unsigned lastRowOffset = (kGameInfoSlotCountExpected - 1u) * kGameInfoSlotStride;
    if (!begin1 || begin1 > 0xFFFFFFFFu - lastRowOffset - 4u) {
        c.reason = "slot_rows_unreadable";
        *census = c;
        return false;
    }
    unsigned first[kGameInfoSlotCountExpected];
    unsigned second[kGameInfoSlotCountExpected];
    for (unsigned i = 0u; i < kGameInfoSlotCountExpected; ++i) {
        if (!readDword(begin1 + i * kGameInfoSlotStride + kGameInfoPlayerTypeOffset, &first[i])) {
            c.reason = "slot_type_unreadable";
            *census = c;
            return false;
        }
    }
    if (!readDword(gameInfo + kGameInfoSlotBeginOffset, &begin2) ||
        !readDword(gameInfo + kGameInfoSlotCountOffset, &count2)) {
        *census = c;
        return false;
    }
    if (begin2 != begin1 || count2 != count1) {
        c.reason = "native_census_unstable_header";
        *census = c;
        return false;
    }
    for (unsigned i = 0u; i < kGameInfoSlotCountExpected; ++i) {
        if (!readDword(begin2 + i * kGameInfoSlotStride + kGameInfoPlayerTypeOffset, &second[i])) {
            c.reason = "slot_type_unreadable";
            *census = c;
            return false;
        }
    }
    if (!readDword(gameInfo + kGameInfoSlotBeginOffset, &begin3) ||
        !readDword(gameInfo + kGameInfoSlotCountOffset, &count3)) {
        *census = c;
        return false;
    }
    if (begin3 != begin1 || count3 != count1) {
        c.reason = "native_census_unstable_header";
        *census = c;
        return false;
    }
    for (unsigned i = 0u; i < kGameInfoSlotCountExpected; ++i) {
        if (first[i] != second[i]) {
            c.reason = "native_census_unstable_rows";
            *census = c;
            return false;
        }
        c.playerTypes[i] = second[i];
        if (second[i] == kNativePlayerHost) ++c.hostRows;
        else if (second[i] == kNativePlayerOpenA || second[i] == kNativePlayerOpenB) ++c.openRows;
        else ++c.otherCountedRows;
    }
    c.reason = "native_census_stable";
    *census = c;
    return true;
}

struct SoloCensusTestMemory {
    unsigned gameInfo;
    unsigned slotBegin;
    unsigned types[kGameInfoSlotCountExpected];
    unsigned reads;
    unsigned headerReads;
    unsigned countReads;
    unsigned rowReads;
    unsigned failAtRead;
    unsigned flipHeaderRead;
    unsigned flipCountRead;
    unsigned flipRowRead;
};

SoloCensusTestMemory* g_soloCensusTestMemory = 0;

bool ReadSoloCensusTestDword(unsigned address, unsigned* out) {
    SoloCensusTestMemory* m = g_soloCensusTestMemory;
    if (!m || !out) return false;
    ++m->reads;
    if (m->failAtRead && m->reads == m->failAtRead) return false;
    if (address == m->gameInfo + kGameInfoSlotBeginOffset) {
        ++m->headerReads;
        *out = m->slotBegin +
            (m->flipHeaderRead && m->headerReads == m->flipHeaderRead ? 0x100u : 0u);
        return true;
    }
    if (address == m->gameInfo + kGameInfoSlotCountOffset) {
        ++m->countReads;
        *out = kGameInfoSlotCountExpected +
            (m->flipCountRead && m->countReads == m->flipCountRead ? 1u : 0u);
        return true;
    }
    for (unsigned i = 0u; i < kGameInfoSlotCountExpected; ++i) {
        if (address == m->slotBegin + i * kGameInfoSlotStride + kGameInfoPlayerTypeOffset) {
            ++m->rowReads;
            *out = m->types[i];
            if (m->flipRowRead && m->rowReads == m->flipRowRead)
                *out = (m->types[i] == kNativePlayerHost ? kNativePlayerOpenB : kNativePlayerHost);
            return true;
        }
    }
    return false;
}

int SoloNativeCensusSelfTest(unsigned* detail) {
    if (detail) *detail = 0u;
    SoloCensusTestMemory m;
    memset(&m, 0, sizeof(m));
    m.gameInfo = 0x1000u;
    m.slotBegin = 0x2000u;
    m.types[0] = kNativePlayerHost;
    for (unsigned i = 1u; i < kGameInfoSlotCountExpected; ++i) m.types[i] = kNativePlayerOpenB;
    g_soloCensusTestMemory = &m;
    SoloNativeCensus census;
    if (!ReadStableNativeCensus(m.gameInfo, &ReadSoloCensusTestDword, &census) ||
        census.hostRows != 1u || census.openRows != 7u || census.otherCountedRows != 0u) {
        if (detail) *detail = 1u;
        g_soloCensusTestMemory = 0;
        return 0;
    }

    memset(&m, 0, sizeof(m));
    m.gameInfo = 0x1000u; m.slotBegin = 0x2000u;
    m.types[0] = kNativePlayerHost;
    for (unsigned i = 1u; i < kGameInfoSlotCountExpected; ++i) m.types[i] = kNativePlayerOpenB;
    m.flipHeaderRead = 2u;
    if (ReadStableNativeCensus(m.gameInfo, &ReadSoloCensusTestDword, &census) ||
        lstrcmpA(census.reason, "native_census_unstable_header") != 0) {
        if (detail) *detail = 2u;
        g_soloCensusTestMemory = 0;
        return 0;
    }

    memset(&m, 0, sizeof(m));
    m.gameInfo = 0x1000u; m.slotBegin = 0x2000u;
    m.types[0] = kNativePlayerHost;
    for (unsigned i = 1u; i < kGameInfoSlotCountExpected; ++i) m.types[i] = kNativePlayerOpenB;
    m.flipCountRead = 2u;
    if (ReadStableNativeCensus(m.gameInfo, &ReadSoloCensusTestDword, &census) ||
        lstrcmpA(census.reason, "native_census_unstable_header") != 0) {
        if (detail) *detail = 6u;
        g_soloCensusTestMemory = 0;
        return 0;
    }

    memset(&m, 0, sizeof(m));
    m.gameInfo = 0x1000u; m.slotBegin = 0x2000u;
    m.types[0] = kNativePlayerHost;
    for (unsigned i = 1u; i < kGameInfoSlotCountExpected; ++i) m.types[i] = kNativePlayerOpenB;
    m.flipRowRead = 9u;
    if (ReadStableNativeCensus(m.gameInfo, &ReadSoloCensusTestDword, &census) ||
        lstrcmpA(census.reason, "native_census_unstable_rows") != 0) {
        if (detail) *detail = 3u;
        g_soloCensusTestMemory = 0;
        return 0;
    }

    memset(&m, 0, sizeof(m));
    m.gameInfo = 0x1000u; m.slotBegin = 0x2000u;
    m.types[0] = kNativePlayerHost;
    for (unsigned i = 1u; i < kGameInfoSlotCountExpected; ++i) m.types[i] = kNativePlayerOpenB;
    m.failAtRead = 5u;
    if (ReadStableNativeCensus(m.gameInfo, &ReadSoloCensusTestDword, &census) ||
        lstrcmpA(census.reason, "slot_type_unreadable") != 0) {
        if (detail) *detail = 4u;
        g_soloCensusTestMemory = 0;
        return 0;
    }

    memset(&m, 0, sizeof(m));
    m.gameInfo = 0x1000u; m.slotBegin = 0x2000u;
    m.types[0] = kNativePlayerHost;
    for (unsigned i = 1u; i < kGameInfoSlotCountExpected; ++i) m.types[i] = kNativePlayerOpenB;
    m.types[1] = kNativePlayerComputer; // counted computer, outside the allowed 7/8 set.
    if (!ReadStableNativeCensus(m.gameInfo, &ReadSoloCensusTestDword, &census) ||
        census.hostRows != 1u || census.otherCountedRows != 1u || census.openRows != 6u) {
        if (detail) *detail = 5u;
        g_soloCensusTestMemory = 0;
        return 0;
    }
    g_soloCensusTestMemory = 0;
    return 1;
}

unsigned BuildSoloValidateStub(unsigned char*, unsigned, unsigned, unsigned, unsigned);
bool SoloValidateStubFieldsConsistent(const unsigned char*, unsigned, unsigned,
                                      unsigned, unsigned, unsigned);
extern "C" __declspec(dllexport) int __cdecl SlSoloValidateHandler(unsigned, unsigned);
const unsigned kSoloValidateStubLength = 57u;

int SoloValidateStubSelfTest(unsigned* detail) {
    if (detail) *detail = 0u;
    unsigned char stub[128];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildSoloValidateStub(stub, stubVa,
        (unsigned)(ULONG_PTR)&SlSoloValidateHandler,
        kSoloValidateResumeVa, kSoloValidateFailVa);
    if (len != kSoloValidateStubLength ||
        !SoloValidateStubFieldsConsistent(stub, stubVa, len,
            (unsigned)(ULONG_PTR)&SlSoloValidateHandler,
            kSoloValidateResumeVa, kSoloValidateFailVa)) {
        if (detail) *detail = 1u;
        return 0;
    }
    return 1;
}

void SoloValidateFactsInit(SoloValidateFacts* f, unsigned teams) {
    if (!f) return;
    memset(f, 0, sizeof(*f));
    f->teamCount = teams;
    f->frameThreadId = GetCurrentThreadId();
    f->callerContext = "not_queried";
    f->reason = "frame_unreadable";
}

// Bounded, read-only eligibility proof for the two native minimum checks. The
// caller supplies a validated snapshot and root value; production obtains both
// through the existing LSS session provider and the pinned engine global.
bool SoloValidateCanBypass(unsigned frame, unsigned teams, unsigned root,
                           const LssSessionStateV1* session, unsigned suppressedGeneration,
                           SoloValidateCallerQueryFn callerQuery, SoloValidateFacts* facts) {
    SoloValidateFacts f;
    SoloValidateFactsInit(&f, teams);
    if (!frame || frame < 0x24u || frame > 0xFFFFFFEBu ||
        !PageCovers(frame - 0x24u, 0x38u)) {
        if (facts) *facts = f;
        return false;
    }
    f.frame = frame;
    f.caller = *(const unsigned*)(frame + 4u);
    f.frameCursor = *(const unsigned*)(frame + 8u);
    f.strictTeams = *(const unsigned*)(frame + 0x0Cu);
    const unsigned outCode = *(const unsigned*)(frame + 0x10u);
    f.frameStrictTeams = f.strictTeams;
    f.frameOutCode = outCode;
    f.occupancy = *(const unsigned*)(frame - 0x24u);

    if (!root || root > 0xFFFFF6D0u) {
        f.reason = "gameinfo_root_mismatch";
        if (facts) *facts = f;
        return false;
    }
    f.gameInfo = root + kGameInfoOffset;
    f.frameGameInfo = f.gameInfo;

    if (f.occupancy < 2u || teams < 2u) {
        if (f.caller == kSoloValidateCallReturnVa) {
            // Preserve the original direct native caller path. The game-state telemetry
            // context is needed only when its trampoline changed the stack return.
            f.nativeCaller = f.caller;
            f.callerContext = "direct_native_caller";
        } else {
            f.queryId = (unsigned)InterlockedIncrement(&g_soloValidateContextQueryId);
            if (!f.queryId)
                f.queryId = (unsigned)InterlockedIncrement(&g_soloValidateContextQueryId);
            const bool queryOk = callerQuery && callerQuery(
                f.gameInfo, f.strictTeams, outCode, f.queryId, &f.nativeCaller,
                &f.callerContext, &f.callerDiagnostic);
            f.queryResult = queryOk ? 1u : 0u;
            if (!queryOk) {
                f.reason = f.callerContext ? f.callerContext : "validate_context_unavailable";
                if (facts) *facts = f;
                return false;
            }
        }
    }

    const bool exactStartGameCaller = f.nativeCaller == kSoloValidateCallReturnVa;
    const bool exactProvenEarlyCaller =
        f.nativeCaller == kSoloValidateEarlyReturnVa &&
        f.callerDiagnostic.context_wrapper_caller == kSoloValidateEarlyParentVa &&
        f.callerDiagnostic.context_wrapper_caller_verified == 1u;
    if ((f.occupancy < 2u || teams < 2u) &&
        !exactStartGameCaller && !exactProvenEarlyCaller) f.reason = "wrong_caller";
    else if (f.strictTeams != 1u) f.reason = "strict_teams_off";
    else if (!outCode || !PageWritable(outCode, 4u)) f.reason = "outcode_unwritable";
    else {
        SoloNativeCensus census;
        if (!ReadStableNativeCensus(f.gameInfo, &ReadU32, &census)) {
            f.slotBegin = census.slotBegin;
            f.slotCount = census.slotCount;
            f.reason = census.reason;
            if (facts) *facts = f;
            return false;
        }
        f.slotBegin = census.slotBegin;
        f.slotCount = census.slotCount;
        f.hostRows = census.hostRows;
        f.openRows = census.openRows;
        f.otherCountedRows = census.otherCountedRows;
        f.generation = session ? session->generation : 0u;
        const unsigned rowsBytes = census.slotCount * kGameInfoSlotStride;
        const bool twoHumanNoAi = IsFrozenTwoHumanNoAi(session);
        const bool threeHumanOpenAi = IsFrozenThreeHumanOpenAi(session);
        const bool multiHumanOpenHostOnly = twoHumanNoAi || threeHumanOpenAi;
        unsigned threeHumanH0 = 0u, threeHumanH3 = 0u;
        if (threeHumanOpenAi) {
            for (unsigned i = 0u; i < 3u; ++i) {
                if (census.playerTypes[i] == 0u) ++threeHumanH0;
                else if (census.playerTypes[i] == 3u) ++threeHumanH3;
            }
        }
        if (census.slotBegin > 0xFFFFFFFFu - rowsBytes ||
            f.frameCursor != census.slotBegin + rowsBytes)
            f.reason = "native_slot_cursor_mismatch";
        else if (!multiHumanOpenHostOnly && f.occupancy != 1u) f.reason = "occupancy_not_one";
        else if (twoHumanNoAi && f.occupancy != 2u) f.reason = "occupancy_not_two";
        else if (threeHumanOpenAi && f.occupancy != 3u) f.reason = "occupancy_not_three";
        else if (teams != 1u) f.reason = "team_count_not_one";
        else if (!multiHumanOpenHostOnly && (f.hostRows != 1u || f.openRows != 7u || f.otherCountedRows != 0u))
            f.reason = "native_host_census_mismatch";
        else if (twoHumanNoAi &&
                 (f.hostRows != 1u || f.otherCountedRows != 1u ||
                  !((census.playerTypes[0] == 0u && census.playerTypes[1] == 3u) ||
                    (census.playerTypes[0] == 3u && census.playerTypes[1] == 0u)) ||
                  f.openRows != 6u))
            f.reason = "native_two_human_census_mismatch";
        else if (threeHumanOpenAi &&
                 (f.hostRows != 1u || f.otherCountedRows != 2u ||
                  threeHumanH0 != 1u || threeHumanH3 != 2u || f.openRows != 5u))
            f.reason = "native_three_human_census_mismatch";
        else if (!multiHumanOpenHostOnly && !IsFrozenLocalSolo(session)) f.reason = "session_not_valid_frozen_solo";
        else if (!suppressedGeneration || suppressedGeneration != session->generation)
            f.reason = "suppression_generation_mismatch";
        else f.reason = "solo_one_host";
    }
    const bool allow = lstrcmpA(f.reason, "solo_one_host") == 0;
    if (facts) *facts = f;
    return allow;
}

extern "C" __declspec(dllexport) int __cdecl SlSoloValidateHandler(unsigned frame,
                                                                    unsigned teams) {
    SoloValidateFacts facts;
    SoloValidateFactsInit(&facts, teams);
    LssSessionStateV1 session;
    const char* sessionReason = 0;
    const bool sessionOk = ReadProductSessionSnapshot(&session, &sessionReason);
    unsigned root = 0u;
    const bool rootOk = ReadU32(kGameInfoRootVa, &root);
    if (!rootOk) facts.reason = "gameinfo_root_unreadable";
    else {
        SoloValidateCanBypass(frame, teams, root, &session,
            (unsigned)InterlockedCompareExchange(&g_soloOpenPlaceholderGeneration, 0, 0),
            &ReadValidateCallerContext, &facts);
        if (!sessionOk && facts.reason && lstrcmpA(facts.reason, "session_not_valid_frozen_solo") == 0)
            facts.reason = sessionReason ? sessionReason : "session_gate_denied";
    }
    if (facts.occupancy < 2u || teams < 2u) {
        ++g_soloValidateSites;
        if (facts.reason && lstrcmpA(facts.reason, "solo_one_host") == 0)
            ++g_soloValidateAllowed;
        else
            ++g_soloValidateDenied;
        if (g_soloValidateSites <= 20u || (g_soloValidateSites % 1000u) == 0u) {
            Log("SOLO_VALIDATE_BRANCH t_ms=%lu tid=%lu query_id=%u query_result=%u frame=0x%08X "
                "raw_frame_4=0x%08X raw_frame_8_cursor=0x%08X raw_frame_C=0x%08X raw_frame_10=0x%08X "
                "decision=%s reason=%s stack_caller=0x%08X native_caller=0x%08X caller_context=%s gi=0x%08X "
                "wrapper_parent=0x%08X wrapper_verified=%u occupancy=%u teams=%u slot_begin=0x%08X slot_count=%u "
                "host0=%u other_counted=%u open7_8=%u "
                "mode=%u generation=%u suppressed_generation=%ld",
                (unsigned long)GetTickCount(), (unsigned long)facts.frameThreadId,
                facts.queryId, facts.queryResult, facts.frame, facts.caller,
                facts.frameCursor, facts.frameStrictTeams, facts.frameOutCode,
                facts.reason && lstrcmpA(facts.reason, "solo_one_host") == 0 ? "WAIVE" : "DENY",
                facts.reason ? facts.reason : "unknown", facts.caller, facts.nativeCaller,
                facts.callerContext ? facts.callerContext : "not_queried", facts.gameInfo,
                facts.callerDiagnostic.context_wrapper_caller,
                facts.callerDiagnostic.context_wrapper_caller_verified,
                facts.occupancy, teams, facts.slotBegin, facts.slotCount,
                facts.hostRows, facts.otherCountedRows, facts.openRows,
                sessionOk ? session.global_mode : 0u, sessionOk ? session.generation : 0u,
                (long)InterlockedCompareExchange(&g_soloOpenPlaceholderGeneration, 0, 0));
        }
    }
    return facts.reason && lstrcmpA(facts.reason, "solo_one_host") == 0 ? 1 : 0;
}

void ProductSessionTestSetLocal() {
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
    s->abi_version = LSS_SESSION_STATE_ABI_V1;
    s->struct_size = (LssU32)sizeof(*s);
    s->phase = LSS_SESSION_FROZEN;
    s->start_kind = LSS_START_LOCAL;
    s->global_mode = LSS_MODE_AI;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    s->generation = s->freeze_generation = 9u;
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

void ProductSessionTestSetSoloOpen() {
    memset(&g_lssProductSessionTestStateV1, 0, sizeof(g_lssProductSessionTestStateV1));
    LssSessionStateV1* s = &g_lssProductSessionTestStateV1;
    s->abi_version = LSS_SESSION_STATE_ABI_V1;
    s->struct_size = (LssU32)sizeof(*s);
    s->phase = LSS_SESSION_FROZEN;
    s->start_kind = LSS_START_LOCAL;
    s->global_mode = LSS_MODE_SOLO;
    s->validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
    s->generation = s->freeze_generation = 19u;
    for (unsigned i = 0u; i < 2u; ++i) {
        s->slots[i].kind = LSS_SLOT_EMPTY;
        s->slots[i].fields = LSS_SLOT_HAS_KIND;
    }
}

unsigned g_soloValidateTestNativeCaller = 0u;
unsigned g_soloValidateTestWrapperCaller = 0u;
bool g_soloValidateTestWrapperCallerVerified = false;
unsigned g_soloValidateTestContextQueries = 0u;
bool g_soloValidateTestContextAvailable = false;
const char* g_soloValidateTestContextReason = "validate_context_inactive_or_mismatch";

bool SoloValidateTestCallerQuery(unsigned gameInfo, unsigned strictTeams, unsigned outCode,
                                 unsigned queryId, unsigned* nativeCaller,
                                 const char** reason,
                                 LssValidateCallerContextDiagV2* evidence) {
    ++g_soloValidateTestContextQueries;
    if (nativeCaller) *nativeCaller = 0u;
    if (reason) *reason = g_soloValidateTestContextReason;
    if (evidence) {
        memset(evidence, 0, sizeof(*evidence));
        evidence->abi_version = LSS_VALIDATE_CALLER_CONTEXT_DIAG_ABI_V2;
        evidence->struct_size = (unsigned)sizeof(*evidence);
        evidence->query_id = queryId;
        evidence->query_thread_id = GetCurrentThreadId();
        evidence->query_game_info = gameInfo;
        evidence->query_strict_teams = strictTeams;
        evidence->query_out_code = outCode;
        evidence->failure_code = LSS_VALIDATE_CONTEXT_FAIL_CONTEXT_MISSING;
        evidence->tls_index = 3u;
        evidence->tls_available = 1u;
    }
    if (!g_soloValidateTestContextAvailable || !nativeCaller || !reason || !evidence)
        return false;
    evidence->query_result = 1u;
    evidence->failure_code = LSS_VALIDATE_CONTEXT_FAIL_NONE;
    evidence->context_present = 1u;
    evidence->context_readable = 1u;
    evidence->context_magic = LSS_VALIDATE_CALLER_CONTEXT_MAGIC_V1;
    evidence->context_abi_version = LSS_VALIDATE_CALLER_CONTEXT_ABI_V1;
    evidence->context_struct_size = (unsigned)sizeof(LssValidateCallerContextV1);
    evidence->context_native_caller = g_soloValidateTestNativeCaller;
    evidence->context_thread_id = GetCurrentThreadId();
    evidence->context_active = 1u;
    evidence->context_frame_valid = 1u;
    evidence->context_body = 0x10001000u;
    evidence->current_body = 0x10001000u;
    evidence->context_game_info = gameInfo;
    evidence->context_strict_teams = strictTeams;
    evidence->context_out_code = outCode;
    evidence->context_wrapper_caller = g_soloValidateTestWrapperCaller;
    evidence->context_wrapper_caller_verified = g_soloValidateTestWrapperCallerVerified ? 1u : 0u;
    if (!ValidateCallerDiagnostic(evidence, gameInfo, strictTeams, outCode,
                                          queryId, GetCurrentThreadId())) {
        *reason = "validate_context_diagnostic_record_invalid";
        return false;
    }
    *nativeCaller = g_soloValidateTestNativeCaller;
    *reason = "validate_context_ready";
    return true;
}

bool SoloValidateExpected(unsigned frame, unsigned teams, unsigned root,
                          const LssSessionStateV1* session, unsigned suppressedGeneration,
                          const char* expectedReason) {
    SoloValidateFacts facts;
    const bool allowed = SoloValidateCanBypass(frame, teams, root, session,
                                               suppressedGeneration,
                                               &SoloValidateTestCallerQuery, &facts);
    return facts.reason && lstrcmpA(facts.reason, expectedReason) == 0 &&
           allowed == (lstrcmpA(expectedReason, "solo_one_host") == 0);
}

int SoloValidateEligibilitySelfTest(unsigned* detail) {
    if (detail) *detail = 0u;
    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const LssSessionStateV1 savedState = g_lssProductSessionTestStateV1;
    const LONG savedSuppressed = InterlockedCompareExchange(&g_soloOpenPlaceholderGeneration, 0, 0);
    const LONG savedDispatcherCarry =
        InterlockedCompareExchange(&g_soloOpenPlaceholderDispatcherCarry, 0, 0);
    const unsigned savedTestNativeCaller = g_soloValidateTestNativeCaller;
    const unsigned savedTestWrapperCaller = g_soloValidateTestWrapperCaller;
    const bool savedTestWrapperCallerVerified = g_soloValidateTestWrapperCallerVerified;
    const unsigned savedTestContextQueries = g_soloValidateTestContextQueries;
    const bool savedTestContextAvailable = g_soloValidateTestContextAvailable;
    const char* savedTestContextReason = g_soloValidateTestContextReason;
    void* giMemory = 0;
    void* rowMemory = 0;
    void* frameMemory = 0;
    void* outMemory = 0;
    unsigned gi = 0u, rows = 0u, frame = 0u, root = 0u;
    LssSessionStateV1 session;
    const char* sessionReason = 0;
    unsigned fail = 0u;
    giMemory = VirtualAlloc(0, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    rowMemory = VirtualAlloc(0, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    frameMemory = VirtualAlloc(0, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    outMemory = VirtualAlloc(0, 0x1000u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!giMemory || !rowMemory || !frameMemory || !outMemory) {
        fail = 1u;
        goto cleanup;
    }

    g_productSessionRequired = 1u;
    g_productSessionTestOverride = true;
    ProductSessionTestSetSoloOpen();
    gi = (unsigned)(ULONG_PTR)giMemory;
    rows = (unsigned)(ULONG_PTR)rowMemory;
    frame = (unsigned)(ULONG_PTR)((unsigned char*)frameMemory + 0x200u);
    root = gi - kGameInfoOffset;
    *(unsigned*)(gi + kGameInfoSlotBeginOffset) = rows;
    *(unsigned*)(gi + kGameInfoSlotCountOffset) = kGameInfoSlotCountExpected;
    for (unsigned i = 0u; i < kGameInfoSlotCountExpected; ++i)
        *(unsigned*)(rows + i * kGameInfoSlotStride) = i == 0u ? kNativePlayerHost : kNativePlayerOpenB;
    *(unsigned*)(frame + 4u) = kSoloValidateCallReturnVa;
    *(unsigned*)(frame + 8u) = rows + kGameInfoSlotCountExpected * kGameInfoSlotStride;
    *(unsigned*)(frame + 0x0Cu) = 1u;
    *(unsigned*)(frame + 0x10u) = (unsigned)(ULONG_PTR)outMemory;
    *(unsigned*)(frame - 0x24u) = 1u;
    g_soloValidateTestNativeCaller = kSoloValidateCallReturnVa;
    g_soloValidateTestWrapperCaller = 0u;
    g_soloValidateTestWrapperCallerVerified = false;
    g_soloValidateTestContextQueries = 0u;
    g_soloValidateTestContextAvailable = false;
    g_soloValidateTestContextReason = "validate_context_inactive_or_mismatch";

    if (!ReadProductSessionSnapshot(&session, &sessionReason) ||
        !SoloValidateExpected(frame, 1u, root, &session, 19u, "solo_one_host")) fail = 2u;
    if (!fail && g_soloValidateTestContextQueries != 0u) fail = 13u;
    *(unsigned*)(frame + 8u) -= 4u;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u,
                                       "native_slot_cursor_mismatch")) fail = 27u;
    *(unsigned*)(frame + 8u) += 4u;

    // A wrapped call needs the exact active game-state telemetry context; the direct native
    // return above remains independent of game-state telemetry availability.
    *(unsigned*)(frame + 4u) = 0x12345678u;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u,
                                       "validate_context_inactive_or_mismatch")) fail = 12u;
    g_soloValidateTestContextAvailable = true;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u, "solo_one_host")) fail = 14u;
    if (!fail) {
        SoloValidateFacts queryFacts;
        const bool allowed = SoloValidateCanBypass(frame, 1u, root, &session, 19u,
            &SoloValidateTestCallerQuery, &queryFacts);
        if (!allowed || !queryFacts.queryId || queryFacts.queryResult != 1u ||
            queryFacts.callerDiagnostic.query_id != queryFacts.queryId ||
            queryFacts.callerDiagnostic.query_thread_id != GetCurrentThreadId() ||
            queryFacts.callerDiagnostic.query_game_info != gi ||
            queryFacts.callerDiagnostic.query_strict_teams != 1u ||
            queryFacts.callerDiagnostic.query_out_code != (unsigned)(ULONG_PTR)outMemory ||
            queryFacts.frame != frame || queryFacts.frameGameInfo != gi ||
            queryFacts.frameCursor != rows + kGameInfoSlotCountExpected * kGameInfoSlotStride ||
            queryFacts.frameStrictTeams != 1u ||
            queryFacts.frameOutCode != (unsigned)(ULONG_PTR)outMemory) fail = 15u;
        if (!fail) {
            const LssValidateCallerContextDiagV2 valid = queryFacts.callerDiagnostic;
            LssValidateCallerContextDiagV2 malformed = valid;
            const unsigned queryOut = (unsigned)(ULONG_PTR)outMemory;
            const unsigned queryTid = GetCurrentThreadId();
            if (!ValidateCallerDiagnostic(&valid, gi, 1u, queryOut,
                                                  queryFacts.queryId, queryTid)) fail = 16u;
            malformed = valid; malformed.tls_available = 0u;
            if (!fail && ValidateCallerDiagnostic(&malformed, gi, 1u, queryOut,
                                                          queryFacts.queryId, queryTid)) fail = 17u;
            malformed = valid; malformed.context_present = 0u;
            if (!fail && ValidateCallerDiagnostic(&malformed, gi, 1u, queryOut,
                                                          queryFacts.queryId, queryTid)) fail = 18u;
            malformed = valid; malformed.context_readable = 0u;
            if (!fail && ValidateCallerDiagnostic(&malformed, gi, 1u, queryOut,
                                                          queryFacts.queryId, queryTid)) fail = 19u;
            malformed = valid; malformed.context_magic = 0u;
            if (!fail && ValidateCallerDiagnostic(&malformed, gi, 1u, queryOut,
                                                          queryFacts.queryId, queryTid)) fail = 20u;
            malformed = valid; malformed.context_struct_size--;
            if (!fail && ValidateCallerDiagnostic(&malformed, gi, 1u, queryOut,
                                                          queryFacts.queryId, queryTid)) fail = 21u;
            malformed = valid; malformed.current_body++;
            if (!fail && ValidateCallerDiagnostic(&malformed, gi, 1u, queryOut,
                                                          queryFacts.queryId, queryTid)) fail = 22u;
            malformed = valid; malformed.context_game_info++;
            if (!fail && ValidateCallerDiagnostic(&malformed, gi, 1u, queryOut,
                                                          queryFacts.queryId, queryTid)) fail = 28u;
        }
    }

    // The earlier validation call is eligible only with the exact verified
    // native wrapper parent and the same frozen SOLO/census proof.
    g_soloValidateTestNativeCaller = kSoloValidateEarlyReturnVa;
    g_soloValidateTestWrapperCaller = kSoloValidateEarlyParentVa;
    g_soloValidateTestWrapperCallerVerified = true;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u, "solo_one_host")) fail = 23u;
    g_soloValidateTestWrapperCaller = kSoloValidateEarlyParentVa + 1u;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u,
                                       "validate_context_diagnostic_record_invalid")) fail = 24u;
    g_soloValidateTestWrapperCaller = kSoloValidateEarlyParentVa;
    g_soloValidateTestWrapperCallerVerified = false;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u,
                                       "validate_context_diagnostic_record_invalid")) fail = 25u;
    g_soloValidateTestWrapperCaller = 0u;
    g_soloValidateTestWrapperCallerVerified = false;
    g_soloValidateTestNativeCaller = kSoloValidateEarlyReturnVa + 1u;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u, "wrong_caller")) fail = 26u;
    g_soloValidateTestNativeCaller = kSoloValidateCallReturnVa;

    g_soloValidateTestNativeCaller = 0x0045BA40u;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u, "wrong_caller")) fail = 3u;
    *(unsigned*)(frame + 4u) = kSoloValidateCallReturnVa;
    g_soloValidateTestNativeCaller = kSoloValidateCallReturnVa;

    *(unsigned*)(frame - 0x24u) = 2u;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u, "occupancy_not_one")) fail = 4u;
    *(unsigned*)(frame - 0x24u) = 1u;
    if (!fail && !SoloValidateExpected(frame, 2u, root, &session, 19u, "team_count_not_one")) fail = 5u;

    *(unsigned*)(rows + kGameInfoSlotStride) = kNativePlayerComputer;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u, "native_host_census_mismatch")) fail = 6u;
    *(unsigned*)(rows + kGameInfoSlotStride) = kNativePlayerOpenB;

    *(unsigned*)(gi + kGameInfoSlotCountOffset) = 7u;
    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 19u, "slot_count_unexpected")) fail = 7u;
    *(unsigned*)(gi + kGameInfoSlotCountOffset) = kGameInfoSlotCountExpected;

    if (!fail && !SoloValidateExpected(frame, 1u, root, &session, 18u, "suppression_generation_mismatch")) fail = 8u;

    ProductSessionTestSetVanilla();
    if (!fail && (ReadProductSessionSnapshot(&session, &sessionReason) ||
        !SoloValidateExpected(frame, 1u, root, &session, 19u, "session_not_valid_frozen_solo"))) fail = 9u;
    ProductSessionTestSetLocal();
    if (!fail && (!ReadProductSessionSnapshot(&session, &sessionReason) ||
        !SoloValidateExpected(frame, 1u, root, &session, 19u, "session_not_valid_frozen_solo"))) fail = 10u;
    ProductSessionTestSetSoloOpen();
    g_lssProductSessionTestStateV1.validity = 0u;
    if (!fail && (ReadProductSessionSnapshot(&session, &sessionReason) ||
        !SoloValidateExpected(frame, 1u, root, &session, 19u, "session_not_valid_frozen_solo"))) fail = 11u;

cleanup:
    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_lssProductSessionTestStateV1 = savedState;
    InterlockedExchange(&g_soloOpenPlaceholderGeneration, savedSuppressed);
    InterlockedExchange(&g_soloOpenPlaceholderDispatcherCarry, savedDispatcherCarry);
    g_soloValidateTestNativeCaller = savedTestNativeCaller;
    g_soloValidateTestWrapperCaller = savedTestWrapperCaller;
    g_soloValidateTestWrapperCallerVerified = savedTestWrapperCallerVerified;
    g_soloValidateTestContextQueries = savedTestContextQueries;
    g_soloValidateTestContextAvailable = savedTestContextAvailable;
    g_soloValidateTestContextReason = savedTestContextReason;
    if (giMemory) VirtualFree(giMemory, 0, MEM_RELEASE);
    if (rowMemory) VirtualFree(rowMemory, 0, MEM_RELEASE);
    if (frameMemory) VirtualFree(frameMemory, 0, MEM_RELEASE);
    if (outMemory) VirtualFree(outMemory, 0, MEM_RELEASE);
    if (detail) *detail = fail;
    return fail == 0u ? 1 : 0;
}

// --- THE RACE REPAIR's counters -------------------------------------
// Deliberately separate from both the row-fix and the MATY counters, so a run can tell
// "the race repair was never reached" from "it was reached and found nothing to do"
// (which is itself a finding: it would mean the row's race id was already valid) from
// "it repaired N rows".
unsigned g_raceSites = 0;          // handler entries that reached the repair pass
unsigned g_raceRepairs = 0;        // rows repaired (one per row whose race id was not usable)
unsigned g_raceBytesWritten = 0;   // 4 per frame local, 4 per row field - never anything else
unsigned g_raceAlreadyOk = 0;      // rows left untouched because their race id was already 0..7
unsigned g_raceRefused = 0;        // entries that refused to write anything, by name
unsigned g_raceReadbackBad = 0;    // writes that did not read back - never counted as a repair
unsigned g_raceFrames = 0;         // how many distinct builder frames the repair acted on
// The per-row record of the LAST repair: the index, the race id written and the two
// pre-values, so the log and the summary can name what a run actually did. The
// randomness is recorded here (and in every repair line) so a run is reproducible
// from its evidence.
unsigned g_raceLastCount = 0;
unsigned g_raceLastRow[kMaxRaceRows];
unsigned g_raceLastId[kMaxRaceRows];
unsigned g_raceLastOldRowId[kMaxRaceRows];
unsigned g_raceLastOldFrameId[kMaxRaceRows];
unsigned g_raceLastOccupied = 0;
unsigned g_raceLastPlaceholder = 0;
unsigned g_raceLastBegin = 0;
unsigned g_raceLastArg = 0;
unsigned g_raceRefuseNoFrame = 0, g_raceRefuseFrameUnreadable = 0,
         g_raceRefuseFrameUnwritable = 0, g_raceRefuseNoRows = 0;
// The RNG state for the random race choice. Deliberately module-owned and NOT the
// engine's RNG: touching the engine's stream would make the match's own random
// decisions (spawns, drops) depend on this module. Seeded once, from the process's own
// tick count and the performance counter, so two runs differ; every value it produces
// is logged.
unsigned g_raceRngState = 0;
unsigned g_raceSeed = 0;
// Track every permitted frame write by address and value. The frame verdict
// rejects unreported changes and verifies each declared value on readback.
unsigned g_raceFrameWrites = 0;
unsigned g_raceFrameWriteVa[8];
unsigned g_raceFrameWriteVal[8];

// --- THE SECOND SITE's counters ---------------------------------------------
// Deliberately SEPARATE from the row-fix counters above: a run must be able to tell
// "the MATY handler was never reached" from "it was reached and refused by name", and
// "the vector already lacked MATY" (the vanilla shape) from "the repair happened".
unsigned g_matySites = 0;          // handler entries
unsigned g_matyRepairs = 0;        // vectors repaired (one dword, or a move + one dword)
unsigned g_matyNone = 0;           // entries that found NO MATY pair - nothing written
unsigned g_matyRefused = 0;        // entries that refused by name - nothing written
unsigned g_matyMoved = 0;          // repairs that had to MOVE the last pair first
unsigned g_matyBytesWritten = 0;   // 4 or 12 per repair, never anything else
unsigned g_matyMissingLs = 0;      // repairs whose pre-shape had no VPTK/SLOC/RSST (a finding)
unsigned g_matyRollbacks = 0;      // detach-time restores that actually wrote
unsigned g_matyGuardCalls = 0;
unsigned g_matyRefuseNoGi = 0, g_matyRefuseGiMismatch = 0,
         g_matyRefuseHeaderRead = 0, g_matyRefuseHeaderWrite = 0, g_matyRefuseTableNull = 0,
         g_matyRefuseTableOrder = 0, g_matyRefuseTableStride = 0, g_matyRefuseCountRange = 0,
         g_matyRefuseTableRead = 0, g_matyRefuseTableWrite = 0, g_matyRefuseDuplicate = 0,
         g_matyRefuseIdxRange = 0, g_matyRefuseReadback = 0;
unsigned g_hostRaceReaderEntries = 0u, g_hostRaceReaderApplied = 0u, g_hostRaceReaderRefused = 0u;
unsigned g_hostRaceReaderRefusalLogs = 0u;
unsigned g_hostRaceRaceNeedleRefusalLogs = 0u;
unsigned g_hostRaceRacePublishRowScanLogs = 0u;
bool g_hostRaceReaderInstalled = false;
unsigned g_hostRaceRacePublishEntries = 0u, g_hostRaceRacePublishArmed = 0u;
unsigned g_hostRaceRacePublishRestored = 0u, g_hostRaceRacePublishRefused = 0u;
unsigned g_hostRaceRacePublishNoop = 0u, g_hostRaceRacePublishRefusalLogs = 0u;
bool g_hostRaceRaceBeforeInstalled = false, g_hostRaceRaceRestoreInstalled = false;

enum HostRaceAiCensusSource {
    kHostRaceAiCensusPublisher = 0u,
    kHostRaceAiCensusReader = 1u,
    kHostRaceAiCensusSourceCount = 2u
};

struct HostRaceAiCensusBudget {
    unsigned generation;
    unsigned callbackCount[kHostRaceAiCensusSourceCount];
    unsigned tableCount[kHostRaceAiCensusSourceCount];
    unsigned tables[kHostRaceAiCensusSourceCount][kHostRaceAiCensusMaxCallbacksPerSource];
    unsigned refusalLoggedMask;
    unsigned capLoggedMask;
};

// The diagnostic is bounded across the process and per generation/source. Repeated table
// pointers are still captured as separate callbacks; eight callbacks/source/generation,
// two generations and three rows/callback bound the maximum at 96 row records.
volatile LONG g_hostRaceAiCensusLock = 0;
HostRaceAiCensusBudget g_hostRaceAiCensusBudgets[kHostRaceAiCensusMaxGenerations];
unsigned g_hostRaceAiCensusBudgetCount = 0u;
volatile LONG g_hostRaceAiCensusCaptureSequence = 0;
unsigned g_hostRaceAiCensusOverflowRefusalLogged[kHostRaceAiCensusSourceCount] = { 0u, 0u };
unsigned g_hostRaceAiCensusOverflowCapLogged[kHostRaceAiCensusSourceCount] = { 0u, 0u };
volatile LONG g_hostRaceAiCensusCalls[kHostRaceAiCensusSourceCount] = { 0, 0 };
volatile LONG g_hostRaceAiCensusBegins = 0, g_hostRaceAiCensusRows = 0, g_hostRaceAiCensusEnds = 0;
volatile LONG g_hostRaceAiCensusRefusals = 0, g_hostRaceAiCensusRefusalLines = 0;
volatile LONG g_hostRaceAiCensusRefusalSuppressed = 0;
volatile LONG g_hostRaceAiCensusCaps = 0, g_hostRaceAiCensusCapLines = 0;
volatile LONG g_hostRaceAiCensusCapSuppressed = 0, g_hostRaceAiCensusDuplicateSuppressed = 0;
volatile LONG g_hostRaceAiCensusLockLosses = 0, g_hostRaceAiCensusLockLossLogged = 0;
volatile LONG g_hostRaceAiCensusTableKeys = 0;

struct HostRaceRacePublishPair {
    unsigned frame;
    unsigned row;
    unsigned slot;
    unsigned threadId;
    unsigned generation;
    unsigned uidLo;
    unsigned uidHi;
    unsigned oldKey;
    unsigned newKey;
    unsigned selectionP;
    unsigned selectedRecord;
    unsigned selectedSbp;
    unsigned groupIndex;
    unsigned bag;
    unsigned resolved;
    unsigned twoHumanOpenAi;
    unsigned targetHeroIndex;
};

// 0 idle, 1 validating/storing on the builder thread, 2 one paired row substitution armed.
volatile LONG g_hostRaceRacePublishState = 0;
HostRaceRacePublishPair g_hostRaceRacePublishPair = {
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u
};

struct HostRaceTwoHumanOpenAiContext {
    unsigned guestCount;
    unsigned hostHeroIndex;
    unsigned guestHeroIndex;
    unsigned guestHeroIndex2;
    unsigned hostUidLo;
    unsigned hostUidHi;
    unsigned guestUidLo;
    unsigned guestUidHi;
    unsigned guestUidLo2;
    unsigned guestUidHi2;
};
typedef int (__cdecl *HostRaceTwoHumanTestReaderFn)(HostRaceTwoHumanOpenAiContext* out);
HostRaceTwoHumanTestReaderFn g_hostRaceTwoHumanTestReader = 0;

void CountRefusal(int code) {
    ++g_refused;
    switch (code) {
    case kSlRefuseNoFrame:                 ++g_refuseNoFrame; break;
    case kSlRefuseArgUnsupported:          ++g_refuseArgUnsupported; break;
    case kSlRefuseCountUnreadable:         ++g_refuseCountUnreadable; break;
    case kSlRefuseCountRange:              ++g_refuseCountRange; break;
    case kSlRefuseTableNull:               ++g_refuseTableNull; break;
    case kSlRefuseTableUnreadable:         ++g_refuseTableUnreadable; break;
    case kSlRefuseTableUnwritable:         ++g_refuseTableUnwritable; break;
    case kSlRefuseNoPlaceholder:           ++g_refuseNoPlaceholder; break;
    case kSlRefuseOccupiedNotOne:          ++g_refuseOccupiedNotOne; break;
    default: break;
    }
}

// ===========================================================================
// 6. the handler, and its scan of the builder's per-call copy
// ===========================================================================
// What the scan found, so the log and the self-tests can see it even on a refusal.
struct SlScan {
    unsigned arg;
    unsigned begin;
    unsigned count;
    unsigned occupied;       // how many rows have a set uid pair
    unsigned occupiedRow;    // that row's index (only meaningful when occupied == 1)
    unsigned occupiedTeam;   // that row's +0x68 (only meaningful when occupied == 1)
    unsigned placeholder;    // the FIRST kind 0 / uid -1:-1 row, or kNoPlaceholder
    unsigned placeholders;   // how many such rows the scan saw
    unsigned spareOffRange;  // third countable rows whose own team is out of the counted range
                             // (diagnostic only since the clamp: they are rewritten, not refused)
    int      code;           // SlCode
    unsigned row;            // set when code == kSlOk
    unsigned team;           // set when code == kSlOk
    unsigned normalizeOccupied;  // set when code == kSlOk: normalise the occupied row's team
    unsigned teamClamped;    // set when code == kSlOk: how many rows the CLAMP rewrote
    unsigned soloOpenPlaceholder; // SOLO only: team is fixed, source kind stays open (0)
};

// The handler accepts the builder's frame and is exported to the self-test host.
extern "C" __declspec(dllexport) int __cdecl SlRowHandler(const unsigned long* frame);
extern "C" __declspec(dllexport) void __cdecl SlHostRaceReaderHandler(unsigned frame, unsigned row,
                                                                  unsigned headerStatus);
extern "C" __declspec(dllexport) void __cdecl SlHostRaceRacePublishBeforeHandler(
    unsigned frame, unsigned row, unsigned slot);
extern "C" __declspec(dllexport) void __cdecl SlHostRaceRacePublishRestoreHandler(
    unsigned frame, unsigned row, unsigned slot);
unsigned BuildHostRaceReaderStub(unsigned char*, unsigned, unsigned);
bool HostRaceReaderStubConsistent(const unsigned char*, unsigned, unsigned, unsigned);
const unsigned kHostRaceReaderStubLength = 36u;
unsigned BuildHostRaceRacePublishStub(unsigned char*, unsigned, unsigned, unsigned,
                                 const unsigned char*, unsigned);
bool HostRaceRacePublishStubConsistent(const unsigned char*, unsigned, unsigned, unsigned,
                                  const unsigned char*, unsigned, unsigned);
const unsigned kHostRaceRacePublishStubLength = 38u;
const unsigned kHostRaceRacePublishStubOffJmp = 33u;
const unsigned kHostRaceRacePublishStubOffJmpField = kHostRaceRacePublishStubOffJmp + 1u;

struct SoloOpenPlaceholderSuppressionState {
    unsigned generation;
    bool dispatcherCarryAvailable;
};

SoloOpenPlaceholderSuppressionState NextSoloOpenPlaceholderSuppression(
    unsigned previousGeneration, bool previousDispatcherCarryAvailable,
    unsigned arg, bool frozenSolo, int code, bool openPlaceholder, unsigned generation,
    bool allowDirectDispatcher = false) {
    SoloOpenPlaceholderSuppressionState next = { 0u, false };
    if (!frozenSolo || code != kSlOk || !openPlaceholder || !generation) return next;
    if (arg == kHostStartArg) {
        next.generation = generation;
        next.dispatcherCarryAvailable = true;
    } else if (arg == kDispatcherArg &&
               ((previousDispatcherCarryAvailable && previousGeneration == generation) ||
                allowDirectDispatcher)) {
        // The dispatcher can preserve only the matching token created by the
        // paired host-start pass, and consumes its one allowed carry.
        next.generation = generation;
    }
    return next;
}

// ---------------------------------------------------------------------------
// The RNG: module-owned, never the engine's. A tiny xorshift32 is enough for
// "which of eight races", it cannot fail, and it takes no lock - the hook path
// stays allocation-free and engine-call-free. Seeded once from the process's own
// tick count and the performance counter, and the SEED is logged, so a run's
// choice is reproducible from its evidence even though the choice itself is random.
// ---------------------------------------------------------------------------
void SeedRaceRng() {
    if (g_raceSeed != 0u) return;
    LARGE_INTEGER pc;
    pc.QuadPart = 0;
    QueryPerformanceCounter(&pc);
    unsigned seed = (unsigned)GetTickCount() ^ (unsigned)(pc.QuadPart & 0xFFFFFFFFu);
    seed ^= ((unsigned)(ULONG_PTR)&g_raceRngState >> 4);
    if (seed == 0u) seed = 0x9E3779B9u;
    g_raceSeed = seed;
    g_raceRngState = seed;
}

unsigned NextRaceIndex() {
    SeedRaceRng();
    unsigned x = g_raceRngState;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    g_raceRngState = x;
    return x % kRaceCount;
}

bool IsUsableRaceId(unsigned id) { return id < kRaceCount; }

// ---------------------------------------------------------------------------
// The unproven native row-identity rewrite remains disabled.
//
// The builder uses the native row identity to choose its subsequent path:
//
//   0x0044680C  cmp dword ptr [ebx+0x70],0xFF     ; the row's own race id
//   0x00446813  jne 0x0044684C                    ; -> the NON-0xFF arm
//   ---- 0xFF arm (the row is a placeholder):
//   0x00446815  cmp dword ptr [ebx+0x8C],0        ; the NAME gate, checked BEFORE the arm
//   0x0044681E  mov eax,[ebp-0x8C] -> slot+0x1C   ; <- the FRAME local
//   0x00446827  mov eax,[ebp-0x90] -> the race NAME via FUN_007A02C0
//   0x00446843  mov [esi+0x28],eax                ; <- the FRAME local
//   0x00446846  mov byte [esi+0x20],1             ; "defaulted" marker
//   ---- NON-0xFF arm:
//   0x0044684C  mov eax,[ebx+0x6C] -> slot+0x1C   ; <- the ROW's hero id
//   0x00446852  mov eax,[ebx+0x70] -> the race NAME via FUN_007A02C0
//   0x00446868  mov [esi+0x28],eax                ; <- the ROW's race id
//   0x0044686B  mov byte [esi+0x20],0
//
// So writing `row+0x70` makes `cmp [ebx+0x70],0xFF` FALSE and the engine takes the
// NON-0xFF arm: `row+0x6C` and `row+0x70` produce the slot's hero id and its race
// name/id, while `[frame-0x8C]`/`[frame-0x90]` are DEAD for that row. The module's
// own documentation claimed the opposite (that the frame locals carried the values),
// which is the second half of the same defect.
//
// And the frame locals are not a usable fallback in this build either: the ONLY
// initialisation in FUN_0044618C is
//   0x0044654D  or dword ptr [ebp-0x90],0xFFFFFFFF
//   0x00446554  or dword ptr [ebp-0x8C],0xFFFFFFFF
//   0x0044655B  mov byte ptr [ebp-0x88],0
// i.e. they start as -1/0 and nothing else in the function writes them before the arm
// reads them. The "engine's own 0xFF/default arm will provide the defaults" claim is
// therefore unsupported twice over: the arm copies -1s, and it is unreachable anyway
// once the row's id is rewritten.
//
// Do not infer a row identity tuple until its native producer and branch
// contract are established; leave the unproven rewrite disabled.
const bool kRaceRepairEnabled = false;

// ---------------------------------------------------------------------------
// THE RACE REPAIR. Called from RunFixUp's acting path, i.e. only after every
// existing guard has passed and the row rule has decided - so it inherits the
// whole guard chain (frame, argument, count, table span readable AND writable,
// one occupied row, a placeholder) and adds only what is specific to the race.
//
// What it writes, for each 0xC8 row whose own race id (row+0x70) is not a usable
// 0..7, into the builder's PER-CALL frame:
//   [frame-0x90] (kFrameRaceIdOffset) := the chosen race id (0..7) - the dword
//       0x0044682D feeds to `FUN_007A02C0` to derive the race NAME that lands in the
//       new GameInfo slot's +0x10, and that 0x00446843 stores as the slot's +0x28
//   [frame-0x8C] (kFrameHeroIdOffset) := the same value - the dword 0x0044681E stores
//       as the slot's +0x1C, which is the field the hero/wargear selector reads
//   row+0x70                          := the same value - so the engine's OWN debug
//       line names what it used, and so a row that takes the non-0xFF arm reads the
//       same id instead of the stale sentinel
// Nothing else is touched: no slot, no record, no engine object. Both frame dwords
// live in the copy `FUN_0044618C` builds and destroys inside the call, i.e. the very
// memory the row fix and the team clamp already write.
//
// Every write is read back; a write that does not read back is counted as
// `race_readback_bad` and NOT as a repair. If the frame is not readable/writable, or
// no row qualifies, nothing is written and the reason is named.
// ---------------------------------------------------------------------------
void RepairRaces(const unsigned long* frame, SlScan* s) {
    ++g_raceSites;
    // DISABLED (review Blocker C): the rule changes the branch the builder takes and its
    // frame-local claim was wrong, so it must not act until the native tuple is proven.
    // The counters still move, so a run shows the rule was reached and did nothing.
    if (!kRaceRepairEnabled) { ++g_raceRefused; return; }
    if (!frame || !s) { ++g_raceRefused; ++g_raceRefuseNoFrame; return; }
    const unsigned frameVa = (unsigned)(ULONG_PTR)frame;
    const unsigned frameLo = frameVa - kFrameRaceIdOffset;      // [ebp-0x90]: id + the two fields above it
    if (!PageCovers(frameLo, 0x10u)) {
        ++g_raceRefused; ++g_raceRefuseFrameUnreadable; return;
    }
    if (!PageWritable(frameLo, 0x10u)) {
        ++g_raceRefused; ++g_raceRefuseFrameUnwritable; return;
    }
    if (s->count < 1u || s->count > kMaxRows || s->begin == 0u) {
        ++g_raceRefused; ++g_raceRefuseNoRows; return;
    }

    unsigned* frameId = (unsigned*)(ULONG_PTR)frameLo;
    unsigned* frameHero = (unsigned*)(ULONG_PTR)(frameVa - kFrameHeroIdOffset);
    unsigned repaired = 0, alreadyOk = 0, logRows = 0;
    for (unsigned i = 0; i < s->count; ++i) {
        unsigned char* row = (unsigned char*)(s->begin + i * kRowStride);
        const unsigned rowRaceId = *(const unsigned*)(row + kRowRaceIdOffset);
        if (IsUsableRaceId(rowRaceId)) { ++alreadyOk; continue; }
        // One random choice per row, made here and logged below: the engine's hero
        // defaults are per-row, so two rows may legitimately take two different races.
        const unsigned chosen = NextRaceIndex();
        const unsigned oldFrame = *frameId;
        *frameId = chosen;
        *frameHero = chosen;
        *(unsigned*)(row + kRowRaceIdOffset) = chosen;
        g_raceBytesWritten += 12u;
        if (g_raceFrameWrites < 8u) {
            g_raceFrameWriteVa[g_raceFrameWrites] = (unsigned)(ULONG_PTR)frameId;
            g_raceFrameWriteVal[g_raceFrameWrites] = chosen;
            ++g_raceFrameWrites;
        }
        if (g_raceFrameWrites < 8u) {
            g_raceFrameWriteVa[g_raceFrameWrites] = (unsigned)(ULONG_PTR)frameHero;
            g_raceFrameWriteVal[g_raceFrameWrites] = chosen;
            ++g_raceFrameWrites;
        }
        const bool rb = (*frameId == chosen) && (*frameHero == chosen) &&
                        (*(const unsigned*)(row + kRowRaceIdOffset) == chosen);
        if (!rb) { ++g_raceReadbackBad; continue; }
        ++repaired;
        if (i == s->occupiedRow) g_raceLastOccupied = chosen;
        if (i == s->row) g_raceLastPlaceholder = chosen;
        if (logRows < kMaxRaceRows) {
            g_raceLastRow[logRows] = i;
            g_raceLastId[logRows] = chosen;
            g_raceLastOldRowId[logRows] = rowRaceId;
            g_raceLastOldFrameId[logRows] = oldFrame;
            ++logRows;
        }
    }
    g_raceLastCount = logRows;
    g_raceLastBegin = s->begin;
    g_raceLastArg = s->arg;
    if (repaired == 0u) {
        // Every row already carried a usable race id: a FINDING, not a failure - the
        // module wrote nothing and says so (the summary counts it as already_ok).
        ++g_raceAlreadyOk;
        return;
    }
    ++g_raceRepairs;
    ++g_raceFrames;
    // The log line, one line for the whole decision, including the randomness. It is
    // built by ONE bounded snprintf (the wvsprintfA overflow class this module already
    // crashed on once) and capped well below the 1024-byte line buffer.
    char races[kMaxRaceRows * 48];
    unsigned n = 0;
    races[0] = '\0';
    for (unsigned k = 0; k < logRows; ++k) {
        if (n + 48u >= sizeof(races)) break;
        _snprintf(races + n, sizeof(races) - n, "%srow%u=%u(%s) old_row=%u old_frame=%u",
                  k ? " " : "", g_raceLastRow[k], g_raceLastId[k],
                  kRaceNames[g_raceLastId[k]], g_raceLastOldRowId[k],
                  g_raceLastOldFrameId[k]);
        races[sizeof(races) - 1] = '\0';
        n = (unsigned)lstrlenA(races);
    }
    Log("START_RACE arg=%u rows=%u repaired=%u already_ok=%u seed=0x%08X begin=0x%08X occupied_race=%u "
        "placeholder_race=%u %s",
        s->arg, s->count, repaired, alreadyOk, g_raceSeed, s->begin,
        g_raceLastOccupied, g_raceLastPlaceholder, races);
}

// The scan + decision + (only then) the two stores. The handler is a thin wrapper
// around this so the self-tests drive the real thing, not a re-implementation.
int RunFixUp(const unsigned long* frame, SlScan* out, bool keepSoloOpenPlaceholder = false,
             unsigned expectedOccupied = 1u) {
    SlScan s;
    s.arg = 0; s.begin = 0; s.count = 0; s.occupied = 0; s.occupiedRow = 0; s.occupiedTeam = 0;
    s.placeholder = kNoPlaceholder; s.placeholders = 0; s.spareOffRange = 0;
    s.code = kSlOk; s.row = 0; s.team = 0; s.normalizeOccupied = 0;
    s.teamClamped = 0; s.soloOpenPlaceholder = 0;

    unsigned occupiedMask = 0u;
    int code = kSlOk;
    // ---- guard 1: the frame itself ---------------------------------------
    if (!frame) {
        code = kSlRefuseNoFrame;
    } else {
        const unsigned frameVa = (unsigned)(ULONG_PTR)frame;
        // ---- guard 2: the builder's argument (the two population passes) -----
        if (!ReadU32(frameVa + kFrameArgOffset, &s.arg)) {
            code = kSlRefuseNoFrame;
        } else if ((code = DecideArg(s.arg)) != kSlOk) {
            // refuse: neither the host start's pass nor the dispatcher's
        } else if (!ReadU32(frameVa - kFrameTableBeginOffset, &s.begin) ||
                   !ReadU32(frameVa - kFrameTableCountOffset, &s.count)) {
            code = kSlRefuseCountUnreadable;
        } else if (s.count < 1u || s.count > kMaxRows) {
            // The count range is checked HERE as well as in DecideRows, because it
            // bounds the span arithmetic below; DecideRows owns the reported code so
            // there is exactly one place that decides it.
            code = kSlRefuseCountRange;
        } else if (s.begin == 0) {
            code = kSlRefuseTableNull;
        } else {
            // ---- guard: ONE page check over the WHOLE span the loop walks ----
            const unsigned span = s.count * kRowStride;
            if (!PageCovers(s.begin, span)) {
                code = kSlRefuseTableUnreadable;
            } else if (!PageWritable(s.begin, span)) {
                code = kSlRefuseTableUnwritable;
            } else {
                // The scan. The span is proven readable and writable, so the row
                // reads below are direct - the same discipline the gate's fix-up uses.
                for (unsigned i = 0; i < s.count; ++i) {
                    const unsigned char* row = (const unsigned char*)(s.begin + i * kRowStride);
                    const unsigned kind = *(const unsigned*)(row + kRowKindOffset);
                    const unsigned lo   = *(const unsigned*)(row + kRowUidLoOffset);
                    const unsigned hi   = *(const unsigned*)(row + kRowUidHiOffset);
                    const unsigned team = *(const unsigned*)(row + kRowTeamOffset);
                    if (UidPairSet(lo, hi)) {
                        ++s.occupied;
                        if (i < 32u) occupiedMask |= (1u << i);
                        s.occupiedRow = i;
                        if (s.occupied == 1u || team > kMaxOccupiedTeam) s.occupiedTeam = team;
                    } else if (IsPlaceholder(kind, lo, hi)) {
                        ++s.placeholders;
                        if (s.placeholder == kNoPlaceholder) s.placeholder = i;
                    } else if (IsCountableKind(kind)) {
                        // A third countable row reaches the team bound; count its out-of-range team
                        // for diagnostics and normalize it in the checked copy.
                        if (team > kMaxOccupiedTeam) { ++s.spareOffRange; ++g_spareOffRange; }
                    }
                }
                if (s.occupied == 1u) ++g_occupied1; else if (s.occupied == 0u) ++g_occupied0; else ++g_occupiedN;
                if (s.placeholders > 0u) ++g_placeholderFound;
                // ---- the pure row rule: every remaining guard, before any store --
                code = DecideRowsForExpected(s.count, s.occupied, expectedOccupied, s.placeholder,
                                             s.occupiedTeam, &s.row, &s.team, &s.normalizeOccupied);
                if (code == kSlOk) {
                    // ============== THE ONLY STORES THIS MODULE MAKES ==========
                    // 1. occupied rows whose team is outside the counted pair: normalize to team 0.
                    if (s.normalizeOccupied) {
                        for (unsigned i = 0; i < s.count; ++i) {
                            if (i < 32u && (occupiedMask & (1u << i)) != 0u) {
                                unsigned char* occupiedRow = (unsigned char*)(s.begin + i * kRowStride);
                                if (*(const unsigned*)(occupiedRow + kRowTeamOffset) != kCanonicalTeam) {
                                    *(unsigned*)(occupiedRow + kRowTeamOffset) = kCanonicalTeam;
                                    g_bytesWritten += 4u;
                                    ++g_teamNormalized;
                                }
                            }
                        }
                    }
                    // 2. the placeholder's team is the complement of the (possibly
                    //    normalised) occupied team. In frozen SOLO / two-human OPEN no-AI its kind
                    //    remains 0, so the native builder emits OPEN type 8.
                    unsigned char* target = (unsigned char*)(s.begin + s.row * kRowStride);
                    *(unsigned*)(target + kRowTeamOffset) = s.team;
                    if (keepSoloOpenPlaceholder) {
                        s.soloOpenPlaceholder = 1u;
                        g_bytesWritten += 4u;
                    } else {
                        *(unsigned*)(target + kRowKindOffset) = kKindSpare;
                        g_bytesWritten += 8u;
                        ++g_fixes;
                        if (s.team == 0u) ++g_team0; else ++g_team1;
                    }
                    // 3. THE TEAM CLAMP
                    for (unsigned i = 0; i < s.count; ++i) {
                        if ((i < 32u && (occupiedMask & (1u << i)) != 0u) || i == s.row) continue;
                        unsigned char* other = (unsigned char*)(s.begin + i * kRowStride);
                        unsigned clamped = 0;
                        if (DecideTeamClamp(*(unsigned*)(other + kRowTeamOffset), &clamped)) {
                            *(unsigned*)(other + kRowTeamOffset) = clamped;
                            g_bytesWritten += 4u;
                            ++g_teamClamped;
                            ++s.teamClamped;
                        }
                    }
                    RepairRaces(frame, &s);
                }
            }
        }
    }
    s.code = code;
    if (code != kSlOk) CountRefusal(code);
    ++g_guardCalls;
    if (out) *out = s;
    return code;
}

extern "C" __declspec(dllexport) int __cdecl SlRowHandler(const unsigned long* frame) {
    const char* productReason = 0;
    LssSessionStateV1 session;
    if (!ReadProductSessionSnapshot(&session, &productReason)) {
        InterlockedExchange(&g_soloOpenPlaceholderGeneration, 0);
        InterlockedExchange(&g_soloOpenPlaceholderDispatcherCarry, 0);
        ++g_productSessionHeld;
        if (g_productSessionHeld <= 20u || (g_productSessionHeld % 5000u) == 0u)
            Log("PRODUCT_SESSION_HOLD writer=slot_row reason=%s (native builder replay continues; no frame/table read or write)",
                productReason ? productReason : "unknown");
        return 0;
    }
    const bool twoHumanOpenAi = IsFrozenTwoHumanOpenAi(&session);
    const bool twoHumanNoAi = IsFrozenTwoHumanNoAi(&session);
    const bool threeHumanOpenAi = IsFrozenThreeHumanOpenAi(&session);
    const bool keepOpenPlaceholder = IsFrozenLocalSolo(&session) || twoHumanNoAi || threeHumanOpenAi;
    // Snapshot the paired-start provenance before invalidating it. Only a
    // successful host-start pass can create it; one successful dispatcher pass
    // may carry that exact generation once into its paired validation.
    const unsigned previousGeneration = (unsigned)InterlockedCompareExchange(
        &g_soloOpenPlaceholderGeneration, 0, 0);
    const bool previousDispatcherCarryAvailable =
        InterlockedCompareExchange(&g_soloOpenPlaceholderDispatcherCarry, 0, 0) != 0;
    InterlockedExchange(&g_soloOpenPlaceholderGeneration, 0);
    InterlockedExchange(&g_soloOpenPlaceholderDispatcherCarry, 0);
    ++g_sites;
    SlScan s;
    const unsigned expectedOccupied = threeHumanOpenAi ? 3u : (twoHumanOpenAi ? 2u : 1u);
    const int code = RunFixUp(frame, &s, keepOpenPlaceholder, expectedOccupied);
    const SoloOpenPlaceholderSuppressionState suppression = NextSoloOpenPlaceholderSuppression(
        previousGeneration, previousDispatcherCarryAvailable, s.arg, keepOpenPlaceholder, code,
        s.soloOpenPlaceholder, session.generation, twoHumanNoAi || threeHumanOpenAi);
    InterlockedExchange(&g_soloOpenPlaceholderGeneration, (LONG)suppression.generation);
    InterlockedExchange(&g_soloOpenPlaceholderDispatcherCarry,
                        suppression.dispatcherCarryAvailable ? 1 : 0);
    if (s.arg == kHostStartArg) ++g_arg0;
    else if (s.arg == kDispatcherArg) ++g_arg1;
    else ++g_argOther;
    if (s.count >= 1u && s.count <= kMaxRows) ++g_countOk; else ++g_countBad;

    // The throttle: the first kLogEvents events of each kind in full, then a sampled
    // line, so a run's log is small but a "nothing happened" case is never silent.
    const unsigned kLogEvents = 20u;
    if (code == kSlOk) {
        if (s.soloOpenPlaceholder) {
            Log("START_SLOTS_SOLO_OPEN count=%u row=%u kind=0->0 team=%u occupied=%u occupied_team=%u "
                "clamped=%u normalized=%u generation=%u arg=%u begin=0x%08X",
                s.count, s.row, s.team, s.occupied, s.occupiedTeam, s.teamClamped,
                s.normalizeOccupied, session.generation, s.arg, s.begin);
        } else if (g_fixes <= kLogEvents) {
            if (s.normalizeOccupied) {
                // The occupied row's team was outside the counted pair and WAS rewritten
                // to 0, so the line says so explicitly: `<was> -> 0`. `clamped=` is how
                // many OTHER rows the team clamp rewrote on this call (one dword each),
                // which is the number that says whether the builder's loop bound was left
                // alone: it is only left alone when no row keeps an out-of-range team.
                Log("START_SLOTS count=%u row=%u kind 0->2 team=%u occupied=%u occupied_team=%u -> 0 "
                    "clamped=%u normalized=1 arg=%u begin=0x%08X",
                    s.count, s.row, s.team, s.occupied, s.occupiedTeam, s.teamClamped, s.arg, s.begin);
            } else {
                Log("START_SLOTS count=%u row=%u kind 0->2 team=%u occupied=%u occupied_team=%u "
                    "clamped=%u normalized=0 arg=%u begin=0x%08X",
                    s.count, s.row, s.team, s.occupied, s.occupiedTeam, s.teamClamped, s.arg, s.begin);
            }
        }
    } else if (g_refused <= kLogEvents) {
        Log("START_SLOTS_REFUSE guard=%s count=%u arg=%u rows=%u occupied=%u occupied_team=%u "
            "placeholders=%u spare_off_range=%u begin=0x%08X",
            CodeName(code), s.count, s.arg, s.count, s.occupied, s.occupiedTeam,
            s.placeholders, s.spareOffRange, s.begin);
    }
    if (g_sites <= 5u || (g_sites % 5000u) == 0u) {
        Log("START_SLOTS_SEEN call=%u arg=%u count=%u occupied=%u placeholders=%u spare_off_range=%u "
            "clamped=%u guard=%s act=%d",
            g_sites, s.arg, s.count, s.occupied, s.placeholders, s.spareOffRange, s.teamClamped,
            CodeName(code), code == kSlOk ? 1 : 0);
    }
    return code == kSlOk ? 1 : 0;
}

// Written when the module is unloaded (normal game exit), so the run's log ends with
// the numbers a result needs even when nothing was fixed.
//
// The two sites report SEPARATELY: the row fix's block is written exactly when the first
// site was installed or reached, and the MATY block exactly when the second was - so
// "the second hook never ran" and "it ran and found nothing to do" can never be confused
// with "the first hook did nothing".
void LogSummary() {
    if (g_sites || g_installed) {
        Log("START_SLOTS_SUMMARY sites=%u fixes=%u refused=%u arg0=%u arg1=%u arg_other=%u "
            "count_ok=%u count_bad=%u occupied0=%u occupied1=%u occupied_ge2=%u "
            "placeholder_found=%u team0=%u team1=%u occupied_team_normalized=%u team_clamped=%u "
            "bytes_written=%u installed=%u product_session_required=%u product_session_held=%u",
            g_sites, g_fixes, g_refused, g_arg0, g_arg1, g_argOther,
            g_countOk, g_countBad, g_occupied0, g_occupied1, g_occupiedN,
            g_placeholderFound, g_team0, g_team1, g_teamNormalized, g_teamClamped, g_bytesWritten,
            g_installed ? 1u : 0u, g_productSessionRequired, g_productSessionHeld);
        // One field per guard, so "the table was not there" (table_null/count_unreadable), "the
        // lobby is not the one-human state" (occupied_not_one) and "the fix-up ran" are never
        // collapsed into one. `team_clamped` is not a guard but the clamp's own count - one per
        // out-of-range row that is neither the occupied row nor the placeholder - and it is the
        // field that says whether any row was left with a team the builder's loop could alias.
        Log("START_SLOTS_GUARDS calls=%u no_frame=%u arg_unsupported=%u count_unreadable=%u "
            "count_range=%u table_null=%u table_unreadable=%u table_unwritable=%u "
            "no_placeholder=%u occupied_not_one=%u team_clamped=%u spare_off_range=%u",
            g_guardCalls, g_refuseNoFrame, g_refuseArgUnsupported, g_refuseCountUnreadable,
            g_refuseCountRange, g_refuseTableNull, g_refuseTableUnreadable,
            g_refuseTableUnwritable, g_refuseNoPlaceholder, g_refuseOccupiedNotOne,
            g_teamClamped, g_spareOffRange);
    }
    // ---- THE SECOND SITE's end-of-run block --------------------------------
    if (g_matySites || g_matyInstalled) {
        Log("MATYFIX_SUMMARY sites=%u repaired=%u none=%u refused=%u moved=%u missing_ls=%u "
            "bytes_written=%u rollbacks=%u installed=%u",
            g_matySites, g_matyRepairs, g_matyNone, g_matyRefused, g_matyMoved, g_matyMissingLs,
            g_matyBytesWritten, g_matyRollbacks, g_matyInstalled ? 1u : 0u);
        Log("MATYFIX_GUARDS calls=%u no_gi=%u gi_mismatch=%u "
            "header_unreadable=%u header_unwritable=%u table_null=%u table_order=%u "
            "table_stride=%u count_range=%u table_unreadable=%u table_unwritable=%u "
            "duplicate=%u idx_range=%u end_readback=%u",
            g_matyGuardCalls, g_matyRefuseNoGi, g_matyRefuseGiMismatch,
            g_matyRefuseHeaderRead, g_matyRefuseHeaderWrite, g_matyRefuseTableNull,
            g_matyRefuseTableOrder, g_matyRefuseTableStride, g_matyRefuseCountRange,
            g_matyRefuseTableRead, g_matyRefuseTableWrite, g_matyRefuseDuplicate,
            g_matyRefuseIdxRange, g_matyRefuseReadback);
    }
    // ---- THE RACE REPAIR's end-of-run block -------------------------
    // A run must be able to tell "the row fix never acted, so the race repair never
    // ran" (sites=0) from "the row fix acted and every row already carried a usable
    // race id" (already_ok) from "N rows were given a random race" - and, in that last
    // case, WHICH races, because that is the run's randomness and it has to be
    // reproducible from the evidence.
    if (g_raceSites || g_raceRefused) {
        Log("START_RACE_SUMMARY sites=%u repaired=%u already_ok=%u refused=%u readback_bad=%u "
            "bytes_written=%u frames=%u seed=0x%08X occupied_race=%u placeholder_race=%u",
            g_raceSites, g_raceRepairs, g_raceAlreadyOk, g_raceRefused, g_raceReadbackBad,
            g_raceBytesWritten, g_raceFrames, g_raceSeed,
            g_raceLastOccupied, g_raceLastPlaceholder);
        Log("START_RACE_GUARDS no_frame=%u frame_unreadable=%u frame_unwritable=%u no_rows=%u "
            "last_arg=%u last_begin=0x%08X last_rows=%u",
            g_raceRefuseNoFrame, g_raceRefuseFrameUnreadable, g_raceRefuseFrameUnwritable,
            g_raceRefuseNoRows, g_raceLastArg, g_raceLastBegin, g_raceLastCount);
        if (g_raceLastCount) {
            char races[kMaxRaceRows * 48];
            unsigned n = 0;
            races[0] = '\0';
            for (unsigned k = 0; k < g_raceLastCount && k < kMaxRaceRows; ++k) {
                if (n + 48u >= sizeof(races)) break;
                _snprintf(races + n, sizeof(races) - n, "%srow%u=%u(%s) old_row=%u old_frame=%u",
                          k ? " " : "", g_raceLastRow[k], g_raceLastId[k],
                          kRaceNames[g_raceLastId[k]], g_raceLastOldRowId[k],
                          g_raceLastOldFrameId[k]);
                races[sizeof(races) - 1] = '\0';
                n = (unsigned)lstrlenA(races);
            }
            Log("START_RACE_CHOICE %s", races);
        }
    }
    if (g_hostRaceReaderEntries || g_hostRaceReaderInstalled) {
        Log("HOST_RACE_READER_SUMMARY entries=%u applied=%u refused=%u installed=%u",
            g_hostRaceReaderEntries, g_hostRaceReaderApplied, g_hostRaceReaderRefused,
            g_hostRaceReaderInstalled ? 1u : 0u);
    }
    if (g_hostRaceRacePublishEntries || g_hostRaceRaceBeforeInstalled || g_hostRaceRaceRestoreInstalled) {
        Log("HOST_RACE_RACE_PUBLISH_SUMMARY entries=%u armed=%u restored=%u refused=%u noop=%u "
            "before_installed=%u restore_installed=%u state=%ld",
            g_hostRaceRacePublishEntries, g_hostRaceRacePublishArmed, g_hostRaceRacePublishRestored,
            g_hostRaceRacePublishRefused, g_hostRaceRacePublishNoop,
            g_hostRaceRaceBeforeInstalled ? 1u : 0u, g_hostRaceRaceRestoreInstalled ? 1u : 0u,
            (long)InterlockedCompareExchange(&g_hostRaceRacePublishState, 0, 0));
    }
    if (g_hostRaceReaderInstalled || g_hostRaceRaceBeforeInstalled || g_hostRaceRaceRestoreInstalled ||
        InterlockedCompareExchange(&g_hostRaceAiCensusCalls[kHostRaceAiCensusPublisher], 0, 0) != 0 ||
        InterlockedCompareExchange(&g_hostRaceAiCensusCalls[kHostRaceAiCensusReader], 0, 0) != 0) {
        Log("HOST_RACE_AI_CENSUS_SUMMARY publisher_calls=%u reader_calls=%u begins=%u row_lines=%u "
            "ends=%u refusal_calls=%u refusal_lines=%u refusal_suppressed=%u "
            "cap_calls=%u cap_lines=%u cap_suppressed=%u duplicate_suppressed=%u "
            "lock_losses=%u budget_generations=%u table_keys=%u",
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusCalls[kHostRaceAiCensusPublisher], 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusCalls[kHostRaceAiCensusReader], 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusBegins, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusRows, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusEnds, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusRefusals, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusRefusalLines, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusRefusalSuppressed, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusCaps, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusCapLines, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusCapSuppressed, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusDuplicateSuppressed, 0, 0),
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusLockLosses, 0, 0),
            g_hostRaceAiCensusBudgetCount,
            (unsigned)InterlockedCompareExchange(&g_hostRaceAiCensusTableKeys, 0, 0));
    }
}

// ===========================================================================
// 7. patch machinery
// ===========================================================================
unsigned char g_saved[kSiteSteal];
#if defined(LSS_UNIFIED_RUNTIME)
bool g_runtimeSiteAttempted = false;
#endif
void* g_stub = 0;
const unsigned char* g_site = (const unsigned char*)kSiteVa;

// THE SECOND SITE's saved bytes and stub. Same machinery, own site: the module installs
// nothing unless BOTH sites verify, and each site's rollback restores only its own five
// bytes.
unsigned char g_matySaved[kMatySiteSteal];
void* g_matyStub = 0;
const unsigned char* g_matySite = (const unsigned char*)kMatySiteVa;

// The SOLO minimum-pair site is installed in the same all-or-nothing transaction.
unsigned char g_soloValidateSaved[kSoloValidateSiteSteal];
void* g_soloValidateStub = 0;
bool g_soloValidateInstalled = false;
const unsigned char* g_soloValidateSite = (const unsigned char*)kSoloValidateSiteVa;

unsigned char g_hostRaceReaderSaved[kHostRaceReaderSiteSteal];
void* g_hostRaceReaderStub = 0;
const unsigned char* g_hostRaceReaderSite = (const unsigned char*)kHostRaceReaderSiteVa;

unsigned char g_hostRaceRaceBeforeSaved[kHostRaceRaceBeforeSiteSteal];
unsigned char g_hostRaceRaceRestoreSaved[kHostRaceRaceRestoreSiteSteal];
void* g_hostRaceRaceBeforeStub = 0;
void* g_hostRaceRaceRestoreStub = 0;
const unsigned char* g_hostRaceRaceBeforeSite = (const unsigned char*)kHostRaceRaceBeforeSiteVa;
const unsigned char* g_hostRaceRaceRestoreSite = (const unsigned char*)kHostRaceRaceRestoreSiteVa;

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    for (unsigned i = 0; i < len; ++i) {
        unsigned char b = 0;
        if (!ReadU8(va + i, &b)) return false;
        if (b != want[i]) return false;
    }
    return true;
}

bool SiteBytesMatch() { return BytesMatch(kSiteVa, kSiteBytes, kSiteSteal); }

// The single place the stub hands control to must still be the engine's own
// instruction: a different instruction at 0x00446204 would make the replay meaningless.
bool ResumeIntact() { return BytesMatch(kResumeVa, kResumeBytes, sizeof(kResumeBytes)); }

// Pin the copy call, kind arm, team store, Validate call, and copy destructor.
bool AnchorsIntact(unsigned* which) {
    struct Anchor { unsigned va; const unsigned char* want; unsigned len; };
    const Anchor a[] = {
        { kCopyCallVa,        kCopyCallBytes,        sizeof(kCopyCallBytes) },
        { kKindArmVa,         kKindArmBytes,         sizeof(kKindArmBytes) },
        { kTeamWriteVa,       kTeamWriteBytes,       sizeof(kTeamWriteBytes) },
        { kValidateCallVa,    kValidateCallBytes,    sizeof(kValidateCallBytes) },
        { kCopyDestroyOwnerVa,kCopyDestroyOwnerBytes,sizeof(kCopyDestroyOwnerBytes) },
        { kCopyDestroyVa,     kCopyDestroyBytes,     sizeof(kCopyDestroyBytes) },
    };
    for (unsigned i = 0; i < sizeof(a) / sizeof(a[0]); ++i) {
        if (!BytesMatch(a[i].va, a[i].want, a[i].len)) {
            if (which) *which = a[i].va;
            return false;
        }
    }
    if (which) *which = 0;
    return true;
}

// The image base and the raw PE identity fields the module actually sees, so a
// refusal can print them.
unsigned g_seenBase = 0, g_seenTimeStamp = 0, g_seenSizeOfImage = 0, g_seenMachine = 0;

bool IdentityOk() {
    HMODULE exe = GetModuleHandleA(0);
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::VerifiedGameImage proof = {};
    if (!lss::runtime::GetVerifiedGameImage(&proof) || proof.module != exe ||
        proof.image_base != (ULONG_PTR)exe) return false;
#endif
    g_seenBase = (unsigned)(ULONG_PTR)exe;
    if ((unsigned)(ULONG_PTR)exe != kImageBase) return false;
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

// The ONLY writer this module has for game code. Every call site targets kSiteVa (the
// static verifier counts them: patch, failure restore, uninstall), and every write is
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
// 8. the stub, byte for byte
// ===========================================================================
// Stack walk, exactly (E = ESP at the site, B = the block base pushfd+pushad leave
// behind, B = E-36):
//
//   off  0  pushfd            ESP = E-4   (the ENTRY flags, saved verbatim)
//   off  1  pushad            ESP = B
//   off  2  push ebp          ESP = B-4, cdecl argument 1
//   off  8  call eax          the handler; its return value is not used
//   off 10  add esp, 4        ESP = B
//   off 13  popad             ESP = E-4, every register back (POPAD writes no flags)
//   off 14  popfd             flags := the ENTRY flags, ESP = E
//   off 15  the two stolen instructions, replayed
//   off 20  jmp 0x00446204    the resume, with the engine's own ESP and flags
unsigned BuildStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;                                    //  0 pushfd
    out[n++] = 0x60;                                    //  1 pushad
    out[n++] = 0x55;                                    //  2 push ebp  (cdecl argument 1)
    out[n++] = 0xB8;                                    //  3 mov eax, <handler>
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&SlRowHandler;
    n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                   //  8 call eax
    out[n++] = 0x83; out[n++] = 0xC4;
    out[n++] = (unsigned char)kStubArgBytes;            // 10 add esp, 4
    out[n++] = 0x61;                                    // 13 popad
    out[n++] = 0x9D;                                    // 14 popfd
    out[n++] = kReplay1Bytes[0]; out[n++] = kReplay1Bytes[1];        // 15 mov edi,esi
    out[n++] = kReplay2Bytes[0]; out[n++] = kReplay2Bytes[1];
    out[n++] = kReplay2Bytes[2];                        // 17 mov [ebp-0x14],esi
    out[n++] = 0xE9;                                    // 20 jmp <the resume>
    { int rel = (int)(kResumeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

// A rel32 field of the emitted stub, decoded back: does the field at `fieldOff` (whose
// instruction ends at fieldOff+4) land exactly on `want`? The arithmetic is 32-bit and
// therefore wraps, which is what makes an allocation on the far side of the address
// space work instead of being rejected by a range test.
bool Rel32LandsOn(const unsigned char* stub, unsigned fieldOff, unsigned stubVa, unsigned want) {
    unsigned jmpRel = 0;
    for (unsigned k = 0; k < 4; ++k) jmpRel |= (unsigned)stub[fieldOff + k] << (8 * k);
    return (unsigned)(stubVa + fieldOff + 4 + jmpRel) == want;
}

// Checks the emitted skeleton positionally and decodes the rel32 field back. A byte
// dump cannot tell a stub that jumps to the resume from one that jumps into the middle
// of its own replay, so the field is not trusted: it is recomputed from where the stub
// was placed.
bool StubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kStubLength) return false;
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;                                       //  0 pushfd
    if (stub[i++] != 0x60) return false;                                       //  1 pushad
    if (stub[i++] != 0x55) return false;                                       //  2 push ebp
    if (stub[i++] != 0xB8) return false;                                       //  3 mov eax,<handler>
    unsigned handler = 0;
    for (unsigned k = 0; k < 4; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&SlRowHandler) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;                  //  8 call eax
    if (stub[i++] != 0x83 || stub[i++] != 0xC4 ||
        stub[i++] != (unsigned char)kStubArgBytes) return false;               // 10 add esp,4
    if (stub[i++] != 0x61) return false;                                       // 13 popad
    if (stub[i++] != 0x9D) return false;                                       // 14 popfd
    if (stub[i++] != kReplay1Bytes[0] || stub[i++] != kReplay1Bytes[1]) return false;
    if (stub[i++] != kReplay2Bytes[0] || stub[i++] != kReplay2Bytes[1] ||
        stub[i++] != kReplay2Bytes[2]) return false;                           // 17 the replay
    if (stub[i++] != 0xE9) return false;                                       // 20 jmp rel32
    const unsigned jmpField = i; i += kStubRelFieldSize;
    if (i != len) return false;                                                // nothing else
    if (jmpField != kStubOffJmpRel32Field) return false;                       // the contract
    return Rel32LandsOn(stub, jmpField, stubVa, kResumeVa);
}

// ===========================================================================
// 8b. THE SECOND SITE - the `MATY` pair, its handler, its stub and its rollback
// ===========================================================================
// Every fact this section depends on is in the header comment above, with the address
// that proves it in the analysed image. The section is ADDITIVE: nothing here touches the
// first site, its stolen bytes, its stub or its guards.
//
// Guard codes, each named in the log and in its own counter. `kMatyNone` is NOT a
// refusal: it is the shape a vanilla three-player lobby produces (no `MATY` pair in the
// vector), and the handler writes nothing at all.
enum MatyCode {
    kMatyOk = 0,                       // the pair was found and dropped
    kMatyNone,                         // no MATY pair: NOTHING written (the vanilla shape)
    kMatyRefuseNoGi,                   // the pointer the stub pushed is null
    kMatyRefuseGiMismatch,             // gi != *(0x01335A78) + 0x118
    kMatyRefuseHeaderUnreadable,       // the 12-byte header at gi+0xD60 is not readable
    kMatyRefuseHeaderUnwritable,       // ... or not writable
    kMatyRefuseTableNull,              // begin == 0
    kMatyRefuseTableOrder,             // end < begin
    kMatyRefuseTableStride,            // (end - begin) % 8 != 0
    kMatyRefuseCountRange,             // count outside 1..64
    kMatyRefuseTableUnreadable,        // the whole span is not one readable region
    kMatyRefuseTableUnwritable,        // ... or it is readable but not writable
    kMatyRefuseDuplicate,              // more than one MATY pair: refuse, do not half-fix
    kMatyRefuseIdxRange,               // the pure rule's own bound
    kMatyRefuseEndReadback             // the end store did not take; the repair is undone
};

const char* MatyCodeName(int code) {
    switch (code) {
    case kMatyOk:                        return "ok";
    case kMatyNone:                      return "none";
    case kMatyRefuseNoGi:                return "maty_no_gi";
    case kMatyRefuseGiMismatch:          return "maty_gi_mismatch";
    case kMatyRefuseHeaderUnreadable:    return "maty_header_unreadable";
    case kMatyRefuseHeaderUnwritable:    return "maty_header_unwritable";
    case kMatyRefuseTableNull:           return "maty_table_null";
    case kMatyRefuseTableOrder:          return "maty_table_order";
    case kMatyRefuseTableStride:         return "maty_table_stride";
    case kMatyRefuseCountRange:          return "maty_count_range";
    case kMatyRefuseTableUnreadable:     return "maty_table_unreadable";
    case kMatyRefuseTableUnwritable:     return "maty_table_unwritable";
    case kMatyRefuseDuplicate:           return "maty_duplicate";
    case kMatyRefuseIdxRange:            return "maty_idx_range";
    case kMatyRefuseEndReadback:         return "maty_end_readback";
    default:                             return "unknown";
    }
}

void CountMatyRefusal(int code) {
    ++g_matyRefused;
    switch (code) {
    case kMatyRefuseNoGi:                ++g_matyRefuseNoGi; break;
    case kMatyRefuseGiMismatch:          ++g_matyRefuseGiMismatch; break;
    case kMatyRefuseHeaderUnreadable:    ++g_matyRefuseHeaderRead; break;
    case kMatyRefuseHeaderUnwritable:    ++g_matyRefuseHeaderWrite; break;
    case kMatyRefuseTableNull:           ++g_matyRefuseTableNull; break;
    case kMatyRefuseTableOrder:          ++g_matyRefuseTableOrder; break;
    case kMatyRefuseTableStride:         ++g_matyRefuseTableStride; break;
    case kMatyRefuseCountRange:          ++g_matyRefuseCountRange; break;
    case kMatyRefuseTableUnreadable:     ++g_matyRefuseTableRead; break;
    case kMatyRefuseTableUnwritable:     ++g_matyRefuseTableWrite; break;
    case kMatyRefuseDuplicate:           ++g_matyRefuseDuplicate; break;
    case kMatyRefuseIdxRange:            ++g_matyRefuseIdxRange; break;
    case kMatyRefuseEndReadback:         ++g_matyRefuseReadback; break;
    default: break;
    }
}

// --- the pure rules (no memory, so the self-test walks every path) -----------
const unsigned kMatyNoIndex = 0xFFFFFFFFu;

// Which pair is dropped, and whether the last pair has to be moved over it first. It is
// the whole decision of this site, in one place: the LAST pair needs only the end
// decrement (the engine's own advance, inverted), any other index needs the move as well.
// Returns kMatyOk and the move flag, or the guard that refuses.
int DecideMatyDrop(unsigned count, unsigned foundIdx, unsigned* outMoved) {
    if (count < 1u || count > kOptionCountMax) return kMatyRefuseCountRange;
    if (foundIdx == kMatyNoIndex || foundIdx >= count) return kMatyRefuseIdxRange;
    if (outMoved) *outMoved = (foundIdx + 1u < count) ? 1u : 0u;
    return kMatyOk;
}

// The read-back rule, as a pure question: did the end word really become end-8? The store
// happens before this can be asked - there is no way to ask it earlier - so the answer is
// what decides whether the repair stands or is undone.
int MatyEndReadbackOk(unsigned endBefore, unsigned endAfter, unsigned readBack) {
    if (endAfter != endBefore - kOptionStride) return 0;
    return readBack == endAfter;
}

// The engine's own warner prints the four bytes of a packed id MSB-first
// (0x0079E9D9-0x0079E9F5: b0 pushed first with `%c%c%c%c` = b3 b2 b1 b0), so
// `0x4D415459` reads as `MATY`. Anything unprintable becomes '.', so a foreign id can
// never split the log line.
void MatyIdChars(unsigned id, char* out) {
    for (unsigned i = 0; i < 4u; ++i) {
        const unsigned char c = (unsigned char)((id >> (24u - 8u * i)) & 0xFFu);
        out[i] = (c >= 0x20u && c < 0x7Fu) ? (char)c : '.';
    }
    out[4] = '\0';
}

// The WHOLE shape, the way the next run's diagnosis needs it: `id=value` per pair, in
// vector order, with the ids as four characters. `cap` bounds the write; the caller's
// buffer is sized for the module's own count ceiling.
unsigned MatyShapeText(const unsigned char* pairs, unsigned count, char* out, unsigned cap) {
    unsigned n = 0;
    if (cap == 0u) return 0u;
    out[0] = '\0';
    for (unsigned i = 0; i < count; ++i) {
        const unsigned id = *(const unsigned*)(pairs + i * kOptionStride);
        const unsigned value = *(const unsigned*)(pairs + i * kOptionStride + 4u);
        char four[8];
        MatyIdChars(id, four);
        if (i) { if (n + 1u < cap) out[n++] = ' '; }
        for (unsigned k = 0; k < 4u && n + 1u < cap; ++k) out[n++] = four[k];
        if (n + 1u < cap) out[n++] = '=';
        // the value, decimal, without any library call
        char dec[16];
        unsigned d = 0;
        if (value == 0u) dec[d++] = '0';
        else {
            char rev[16];
            unsigned r = 0;
            unsigned v = value;
            while (v && r < sizeof(rev)) { rev[r++] = (char)('0' + (v % 10u)); v /= 10u; }
            while (r) dec[d++] = rev[--r];
        }
        for (unsigned k = 0; k < d && n + 1u < cap; ++k) out[n++] = dec[k];
        out[n] = '\0';
    }
    return n;
}

// Which of the engine's own Last Stand ids are present in the shape. A missing one is a
// FINDING, logged and never repaired: this module removes the pair the validator refuses
// and writes nothing else.
unsigned MatyLsMask(const unsigned char* pairs, unsigned count) {
    unsigned mask = 0;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned id = *(const unsigned*)(pairs + i * kOptionStride);
        for (unsigned k = 0; k < 3u; ++k) if (id == kLsOptionIds[k]) mask |= (1u << k);
    }
    return mask;
}

void MatyLsMissingText(unsigned mask, char* out, unsigned cap) {
    unsigned n = 0;
    out[0] = '\0';
    for (unsigned k = 0; k < 3u; ++k) {
        if (mask & (1u << k)) continue;
        char four[8];
        MatyIdChars(kLsOptionIds[k], four);
        if (n && n + 1u < cap) out[n++] = ',';
        for (unsigned j = 0; j < 4u && n + 1u < cap; ++j) out[n++] = four[j];
        if (n < cap) out[n] = '\0';
    }
    if (!n) { const char* none = "-"; for (unsigned j = 0; none[j] && n + 1u < cap; ++j) out[n++] = none[j]; out[n] = '\0'; }
}

// --- the handler -------------------------------------------------------------
// What one entry saw, so the log and the self-tests can report it even on a refusal.
struct MatyScan {
    unsigned gi;
    unsigned begin;
    unsigned end;
    unsigned count;
    unsigned found;        // the index of the MATY pair, or kMatyNoIndex
    unsigned dups;         // how many MATY pairs the whole vector holds
    unsigned matyValue;    // the dropped pair's value
    unsigned moved;        // 1 when the last pair was moved over the dropped one
    unsigned endAfter;     // the end word this repair wrote
    unsigned lsMask;       // which VPTK/SLOC/RSST the pre-shape holds
    unsigned readable;     // 1 only once the whole span passed the page checks
    int      code;         // MatyCode
};

// The repair record the detach-time rollback uses: the LAST repair this process made.
// Every field is a value the module itself wrote or read, so "is it still ours?" is a
// comparison and never a guess.
struct MatyRepairRec {
    unsigned active;
    unsigned gi;
    unsigned begin;
    unsigned endBefore;
    unsigned endAfter;
    unsigned idx;
    unsigned matyValue;
    unsigned moved;
    unsigned movedId;
    unsigned movedValue;
};
MatyRepairRec g_matyRec;

// Undo the repair - the moved pair first (so the vector is complete before it is
// lengthened), then the end word - and ONLY while each value is still the one this module
// wrote: the header must still name the same begin, the end must still be this module's
// value, and the slot must still hold the pair this module put there. Returns a bitmask
// (1 = the pair was restored, 2 = the end was restored).
int MatyUndoRepair() {
    if (!g_matyRec.active) return 0;
    int done = 0;
    const unsigned gi = g_matyRec.gi;
    const unsigned begin = g_matyRec.begin;
    // the vector must still be the one this module repaired
    unsigned nowBegin = 0;
    if (!ReadU32(gi + kOptionVecOffset, &nowBegin) || nowBegin != begin) {
        g_matyRec.active = 0;
        return 0;
    }
    if (g_matyRec.moved) {
        const unsigned slot = begin + g_matyRec.idx * kOptionStride;
        if (PageCovers(slot, kOptionStride) && PageWritable(slot, kOptionStride)) {
            const unsigned slotId = *(const unsigned*)slot;
            const unsigned slotValue = *(const unsigned*)(slot + 4u);
            if (slotId == g_matyRec.movedId && slotValue == g_matyRec.movedValue) {
                *(unsigned*)slot = kMatyId;
                *(unsigned*)(slot + 4u) = g_matyRec.matyValue;
                done |= 1;
            }
        }
    }
    if (PageCovers(gi + kOptionEndOffset, 4u) && PageWritable(gi + kOptionEndOffset, 4u)) {
        if (*(const unsigned*)(gi + kOptionEndOffset) == g_matyRec.endAfter) {
            *(unsigned*)(gi + kOptionEndOffset) = g_matyRec.endBefore;
            done |= 2;
        }
    }
    g_matyRec.active = 0;
    return done;
}

// Called from Uninstall() (DLL_PROCESS_DETACH). It writes nothing unless the state is
// still this module's, never frees anything, and never touches a container this module did
// not repair.
int MatyRollback() {
    const int done = MatyUndoRepair();
    if (done) ++g_matyRollbacks;
    return done;
}

// The handler, exactly as the design specifies it: `gi` is the GameInfo pointer the stub
// took out of the intercepted call's own argument slot, `root` is what the stub read from
// the engine's manager global. The handler REFUSES unless the two agree, so the provenance
// is a live comparison and never an assumption. It is exported so the self-test host can
// drive it directly (the executed-stub check drives it through the real stub as well).
extern "C" __declspec(dllexport) int __cdecl SlMatyHandler(unsigned gi, unsigned root);

int RunMatyFix(unsigned gi, unsigned root, MatyScan* out) {
    MatyScan s;
    s.gi = gi; s.begin = 0; s.end = 0; s.count = 0; s.found = kMatyNoIndex; s.dups = 0;
    s.matyValue = 0; s.moved = 0; s.endAfter = 0; s.lsMask = 0; s.readable = 0; s.code = kMatyOk;

    int code = kMatyOk;
    // ---- guard 1: the pointer the stub pushed -----------------------------
    if (gi == 0u) {
        code = kMatyRefuseNoGi;
    // ---- guard 2: THE PROVENANCE. The call's argument IS the GameInfo, and the project's
    // ---- known source for it is *(0x01335A78) + 0x118 - the root the stub read, compared
    // ---- here before anything is read from the vector or written to it.
    } else if (gi != root + kGameInfoOffset) {
        code = kMatyRefuseGiMismatch;
    // ---- guard 3+4: the header, readable AND writable, before anything is read from
    // ---- the vector or written to it.
    } else if (!PageCovers(gi + kOptionVecOffset, kOptionHeaderSize)) {
        code = kMatyRefuseHeaderUnreadable;
    } else if (!PageWritable(gi + kOptionVecOffset, kOptionHeaderSize)) {
        code = kMatyRefuseHeaderUnwritable;
    } else {
        s.begin = *(const unsigned*)(gi + kOptionVecOffset);
        s.end   = *(const unsigned*)(gi + kOptionEndOffset);
        // ---- guard 6..9: the header's own arithmetic -----------------------
        if (s.begin == 0u) {
            code = kMatyRefuseTableNull;
        } else if (s.end < s.begin) {
            code = kMatyRefuseTableOrder;
        } else if (((s.end - s.begin) % kOptionStride) != 0u) {
            code = kMatyRefuseTableStride;
        } else if ((s.end - s.begin) / kOptionStride < 1u ||
                   (s.end - s.begin) / kOptionStride > kOptionCountMax) {
            code = kMatyRefuseCountRange;
        } else {
            s.count = (s.end - s.begin) / kOptionStride;
            // ---- guard 10+11: ONE page check over the WHOLE span the engine walks ---
            const unsigned span = s.count * kOptionStride;
            if (!PageCovers(s.begin, span)) {
                code = kMatyRefuseTableUnreadable;
            } else if (!PageWritable(s.begin, span)) {
                code = kMatyRefuseTableUnwritable;
            } else {
                // From here on the whole span is proven readable AND writable, so the scan
                // below is a direct read - the same discipline the row fix uses.
                s.readable = 1u;
                const unsigned char* pairs = (const unsigned char*)s.begin;
                // the scan: the FIRST `MATY` pair, and how many there are in total
                for (unsigned i = 0; i < s.count; ++i) {
                    const unsigned id = *(const unsigned*)(pairs + i * kOptionStride);
                    if (id == kMatyId) {
                        if (s.found == kMatyNoIndex) {
                            s.found = i;
                            s.matyValue = *(const unsigned*)(pairs + i * kOptionStride + 4u);
                        }
                        ++s.dups;
                    }
                }
                s.lsMask = MatyLsMask(pairs, s.count);
                if (s.dups == 0u) {
                    // THE VANILLA THREE-PLAYER SHAPE: no MATY pair, so NOT ONE BYTE is
                    // written - the property the self-test measures with a whole-image diff.
                    code = kMatyNone;
                } else if (s.dups > 1u) {
                    // A state this module does not understand: refuse rather than leave a
                    // second MATY pair behind and pretend the vector was repaired.
                    code = kMatyRefuseDuplicate;
                } else {
                    code = DecideMatyDrop(s.count, s.found, &s.moved);
                    if (code == kMatyOk) {
                        // ============ THE ONLY STORES OF THIS SITE ============
                        // (a) when the pair is NOT last, the last pair is moved over it -
                        //     two 8-byte moves: one load, one store - so every pair that
                        //     stays in the vector keeps its own id and value. The pair the
                        //     move displaces stays where it is and is dropped by (b); no
                        //     byte outside [begin, end-8) is ever written.
                        if (s.moved) {
                            const unsigned char* lastPair =
                                (const unsigned char*)(s.begin + (s.count - 1u) * kOptionStride);
                            const unsigned lastId = *(const unsigned*)lastPair;
                            const unsigned lastValue = *(const unsigned*)(lastPair + 4u);
                            unsigned char* slot =
                                (unsigned char*)(s.begin + s.found * kOptionStride);
                            *(unsigned*)slot = lastId;
                            *(unsigned*)(slot + 4u) = lastValue;
                            g_matyBytesWritten += 8u;
                            g_matyRec.movedId = lastId;
                            g_matyRec.movedValue = lastValue;
                        }
                        // (b) the end word: `end -= 8`, the exact inverse of the engine's
                        //     own advance 0x0041B2CB `add dword ptr [ecx+4],8`. The element
                        //     leaves the live range; its storage stays owned by the vector.
                        g_matyRec.gi = gi;
                        g_matyRec.begin = s.begin;
                        g_matyRec.endBefore = s.end;
                        g_matyRec.endAfter = s.end - kOptionStride;
                        g_matyRec.idx = s.found;
                        g_matyRec.matyValue = s.matyValue;
                        g_matyRec.moved = s.moved;
                        g_matyRec.active = 1u;
                        s.endAfter = g_matyRec.endAfter;
                        *(unsigned*)(gi + kOptionEndOffset) = s.endAfter;
                        g_matyBytesWritten += 4u;
                        const unsigned back = *(const unsigned*)(gi + kOptionEndOffset);
                        if (!MatyEndReadbackOk(s.end, s.endAfter, back)) {
                            // The store did not take. Undo whatever did and refuse: this
                            // is a state the module does not understand, and a half-repaired
                            // vector must not be left behind.
                            MatyUndoRepair();
                            code = kMatyRefuseEndReadback;
                        } else {
                            ++g_matyRepairs;
                            if (s.lsMask != 7u) ++g_matyMissingLs;
                            if (s.moved) ++g_matyMoved;
                        }
                        // ======================================================
                    }
                }
            }
        }
    }

    s.code = code;
    if (code >= kMatyRefuseNoGi) CountMatyRefusal(code);
    else if (code == kMatyNone) ++g_matyNone;
    ++g_matyGuardCalls;
    if (out) *out = s;
    return code;
}

extern "C" __declspec(dllexport) int __cdecl SlMatyHandler(unsigned gi, unsigned root) {
    const char* productReason = 0;
    if (!ProductSessionAllowsWrites(&productReason)) {
        ++g_productSessionHeld;
        if (g_productSessionHeld <= 20u || (g_productSessionHeld % 5000u) == 0u)
            Log("PRODUCT_SESSION_HOLD writer=slot_maty reason=%s (native validator call is replayed; no GameInfo/vector read or write)",
                productReason ? productReason : "unknown");
        return kMatyNone;
    }
    ++g_matySites;
    MatyScan s;
    const int code = RunMatyFix(gi, root, &s);
    const unsigned kLogEvents = 20u;

    // The shape, BEFORE the repair: count and EVERY pair, so the next run can say whether
    // the missing pair was `MATY` or one of the engine's own Last Stand ids (the builder
    // copies `count-1` pairs, so a source block that does not end at the vector's end loses
    // some other pair). Nothing is ever re-added from this reading - it is a finding.
    if (code != kMatyRefuseNoGi && code != kMatyRefuseGiMismatch && s.readable &&
        (g_matySites <= kLogEvents || (g_matySites % 5000u) == 0u)
#if defined(LSS_UNIFIED_RUNTIME)
        && lss::runtime::LastStandDiagnostics().ShouldLog()
#endif
        ) {
        char shape[kOptionCountMax * 16u + 1u];
        char missing[16];
        MatyShapeText((const unsigned char*)s.begin, s.count, shape, sizeof(shape));
        MatyLsMissingText(s.lsMask, missing, sizeof(missing));
        Log("MATYFIX_SHAPE phase=before count=%u ls_missing=%s gi=0x%08X begin=0x%08X pairs=[%s]",
            s.count, missing, s.gi, s.begin, shape);
    }
    if (code == kMatyOk) {
        if (g_matyRepairs <= kLogEvents
#if defined(LSS_UNIFIED_RUNTIME)
            && lss::runtime::LastStandDiagnostics().ShouldLog()
#endif
            ) {
            char shape[kOptionCountMax * 16u + 1u];
            const unsigned newCount = s.count - 1u;
            MatyShapeText((const unsigned char*)s.begin, newCount, shape, sizeof(shape));
            Log("MATYFIX_REPAIR idx=%u count=%u moved=%u maty_value=%u end=0x%08X -> 0x%08X "
                "writes=%u last=%u gi=0x%08X",
                s.found, s.count, s.moved, s.matyValue, s.end, s.endAfter,
                s.moved ? 12u : 4u, (s.count - 1u), s.gi);
            Log("MATYFIX_SHAPE phase=after count=%u gi=0x%08X end=0x%08X pairs=[%s]",
                newCount, s.gi, s.endAfter, shape);
        }
    } else if (code == kMatyNone) {
        if (g_matyNone <= kLogEvents) {
            Log("MATYFIX_NONE count=%u gi=0x%08X begin=0x%08X (no MATY pair: nothing written - "
                "the vanilla shape)", s.count, s.gi, s.begin);
        }
    } else if (g_matyRefused <= kLogEvents) {
        Log("MATYFIX_REFUSE guard=%s count=%u idx=%u dups=%u gi=0x%08X begin=0x%08X "
            "end=0x%08X", MatyCodeName(code), s.count, s.found, s.dups, s.gi, s.begin, s.end);
    }
    if (g_matySites <= 5u || (g_matySites % 5000u) == 0u) {
        Log("MATYFIX_SEEN call=%u guard=%s act=%d count=%u idx=%u dups=%u",
            g_matySites, MatyCodeName(code), code == kMatyOk ? 1 : 0, s.count, s.found, s.dups);
    }
    return code == kMatyOk ? 1 : 0;
}

// ===========================================================================
// 8c. the second stub, byte for byte, and its own consistency check
// ===========================================================================
// The stack walk, exactly (E = ESP at the site = the slot the call's arg1 sits in,
// B = the block base pushfd+pushad leave behind, B = E-36):
//
//   off  0  pushfd            ESP = E-4   (the ENTRY flags, saved verbatim)
//   off  1  pushad            ESP = B
//   off  2  push [0x01335A78] ESP = B-4, cdecl argument 2 = the engine's manager root
//   off  8  push [esp+0x28]   ESP = B-8, cdecl argument 1 = [E] = the call's own arg1
//   off 12  mov eax, handler
//   off 17  call eax          the handler; its return value is not used
//   off 19  add esp, 8        ESP = B
//   off 22  popad             ESP = E-4 (POPAD writes no flags)
//   off 23  popfd             flags := the ENTRY flags, ESP = E
//   off 24  call 0x0041B9DC   THE STOLEN INSTRUCTION, replayed; `ret 8` leaves ESP = E+8
//   off 29  jmp 0x0045BA74    the resume, with the engine's own ESP and the AL the
//                             replayed validator returned
unsigned BuildMatyStub(unsigned char* out, unsigned stubVa) {
    unsigned n = 0;
    out[n++] = 0x9C;                                    //  0 pushfd
    out[n++] = 0x60;                                    //  1 pushad
    out[n++] = 0xFF; out[n++] = 0x35;                   //  2 push dword ptr [<root>]
    *(unsigned*)(out + n) = kGameInfoRootVa;
    n += 4;
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24;
    out[n++] = (unsigned char)kMatyStubArgDisp;         //  8 push dword ptr [esp+0x28]
    out[n++] = 0xB8;                                    // 12 mov eax, <handler>
    *(unsigned*)(out + n) = (unsigned)(ULONG_PTR)&SlMatyHandler;
    n += 4;
    out[n++] = 0xFF; out[n++] = 0xD0;                   // 17 call eax
    out[n++] = 0x83; out[n++] = 0xC4;
    out[n++] = (unsigned char)kMatyStubArgBytes;        // 19 add esp, 8
    out[n++] = 0x61;                                    // 22 popad
    out[n++] = 0x9D;                                    // 23 popfd
    out[n++] = 0xE8;                                    // 24 the STOLEN `call 0x0041B9DC`
    { int rel = (int)(kMatyCallVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    out[n++] = 0xE9;                                    // 29 jmp <the resume>
    { int rel = (int)(kMatyResumeVa - (stubVa + n + 4)); *(int*)(out + n) = rel; n += 4; }
    return n;
}

// The third stub gates both native minimum checks together. Its allow path
// restores the interrupted machine, reproduces `cmp ecx,2` for the resume flags,
// and skips to A746. Its deny path restores the machine and replays both signed
// comparisons with their original failure target.
unsigned BuildSoloValidateStub(unsigned char* out, unsigned stubVa,
                               unsigned handlerVa = (unsigned)(ULONG_PTR)&SlSoloValidateHandler,
                               unsigned resumeVa = kSoloValidateResumeVa,
                               unsigned failVa = kSoloValidateFailVa) {
    unsigned n = 0u;
    out[n++] = 0x9C;                                           // pushfd
    out[n++] = 0x60;                                           // pushad
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x18; // saved ECX
    out[n++] = 0x55;                                           // EBP frame arg1
    out[n++] = 0xB8; *(unsigned*)(out + n) = handlerVa; n += 4; // helper
    out[n++] = 0xFF; out[n++] = 0xD0;                         // call eax
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x08;       // add esp,8
    out[n++] = 0x85; out[n++] = 0xC0;                         // test eax,eax
    out[n++] = 0x74; out[n++] = 0x0A;                         // jz deny path
    out[n++] = 0x61; out[n++] = 0x9D;                         // popad / popfd
    out[n++] = 0x83; out[n++] = 0xF9; out[n++] = 0x02;       // cmp ecx,2 (resume flags)
    out[n++] = 0xE9; { int rel = (int)(resumeVa - (stubVa + n + 4u));
                      *(int*)(out + n) = rel; n += 4u; }
    out[n++] = 0x61; out[n++] = 0x9D;                         // deny: popad / popfd
    out[n++] = 0x83; out[n++] = 0x7D; out[n++] = 0xDC; out[n++] = 0x02; // cmp [ebp-24],2
    out[n++] = 0x0F; out[n++] = 0x8C;                         // jl fail
    { int rel = (int)(failVa - (stubVa + n + 4u)); *(int*)(out + n) = rel; n += 4u; }
    out[n++] = 0x83; out[n++] = 0xF9; out[n++] = 0x02;       // cmp ecx,2
    out[n++] = 0x0F; out[n++] = 0x8C;                         // jl fail
    { int rel = (int)(failVa - (stubVa + n + 4u)); *(int*)(out + n) = rel; n += 4u; }
    out[n++] = 0xE9; { int rel = (int)(resumeVa - (stubVa + n + 4u));
                      *(int*)(out + n) = rel; n += 4u; }
    return n;
}

bool SoloValidateStubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len,
                                      unsigned handlerVa, unsigned resumeVa, unsigned failVa) {
    if (!stub || len != kSoloValidateStubLength) return false;
    const unsigned char prefix[] = { 0x9C, 0x60, 0xFF, 0x74, 0x24, 0x18, 0x55, 0xB8 };
    for (unsigned i = 0u; i < sizeof(prefix); ++i)
        if (stub[i] != prefix[i]) return false;
    unsigned embeddedHandler = 0u;
    for (unsigned i = 0u; i < 4u; ++i) embeddedHandler |= (unsigned)stub[8u + i] << (8u * i);
    if (embeddedHandler != handlerVa || stub[12] != 0xFF || stub[13] != 0xD0 ||
        stub[14] != 0x83 || stub[15] != 0xC4 || stub[16] != 0x08 ||
        stub[17] != 0x85 || stub[18] != 0xC0 || stub[19] != 0x74 || stub[20] != 0x0A ||
        stub[21] != 0x61 || stub[22] != 0x9D || stub[23] != 0x83 ||
        stub[24] != 0xF9 || stub[25] != 0x02 || stub[26] != 0xE9 ||
        stub[31] != 0x61 || stub[32] != 0x9D ||
        stub[33] != 0x83 || stub[34] != 0x7D || stub[35] != 0xDC || stub[36] != 0x02 ||
        stub[37] != 0x0F || stub[38] != 0x8C || stub[43] != 0x83 ||
        stub[44] != 0xF9 || stub[45] != 0x02 || stub[46] != 0x0F ||
        stub[47] != 0x8C || stub[52] != 0xE9) return false;
    return Rel32LandsOn(stub, 27u, stubVa, resumeVa) &&
           Rel32LandsOn(stub, 39u, stubVa, failVa) &&
           Rel32LandsOn(stub, 48u, stubVa, failVa) &&
           Rel32LandsOn(stub, 53u, stubVa, resumeVa);
}

bool SoloValidateStubIsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    return SoloValidateStubFieldsConsistent(stub, stubVa, len,
        (unsigned)(ULONG_PTR)&SlSoloValidateHandler, kSoloValidateResumeVa, kSoloValidateFailVa);
}

// Positional check of the emitted skeleton plus the THREE decoded fields: the root operand
// must be the engine's own manager global, and the replayed call's field must land on the
// engine's validator while the jmp's field lands on the resume - a stub whose replay
// reached anything else would run the wrong function, and a stub whose root came from
// anywhere else would weaken the provenance guard.
bool MatyStubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned len) {
    if (!stub || len != kMatyStubLength) return false;
    unsigned i = 0;
    if (stub[i++] != 0x9C) return false;                                       //  0 pushfd
    if (stub[i++] != 0x60) return false;                                       //  1 pushad
    if (stub[i++] != 0xFF || stub[i++] != 0x35) return false;                  //  2 push [root]
    unsigned rootOperand = 0;
    for (unsigned k = 0; k < 4; ++k) rootOperand |= (unsigned)stub[i + k] << (8 * k);
    if (rootOperand != kGameInfoRootVa) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0x74 || stub[i++] != 0x24) return false;
    if (stub[i++] != (unsigned char)kMatyStubArgDisp) return false;             //  8 push [esp+0x28]
    if (stub[i++] != 0xB8) return false;                                       // 12 mov eax,<handler>
    unsigned handler = 0;
    for (unsigned k = 0; k < 4; ++k) handler |= (unsigned)stub[i + k] << (8 * k);
    if (handler != (unsigned)(ULONG_PTR)&SlMatyHandler) return false;
    i += 4;
    if (stub[i++] != 0xFF || stub[i++] != 0xD0) return false;                  // 17 call eax
    if (stub[i++] != 0x83 || stub[i++] != 0xC4 ||
        stub[i++] != (unsigned char)kMatyStubArgBytes) return false;           // 19 add esp,8
    if (stub[i++] != 0x61) return false;                                       // 22 popad
    if (stub[i++] != 0x9D) return false;                                       // 23 popfd
    if (stub[i++] != 0xE8) return false;                                       // 24 the replay
    const unsigned replayField = i; i += kStubRelFieldSize;
    if (replayField != kMatyStubOffReplayField) return false;
    if (stub[i++] != 0xE9) return false;                                       // 29 jmp rel32
    const unsigned jmpField = i; i += kStubRelFieldSize;
    if (i != len) return false;                                                // nothing else
    if (jmpField != kMatyStubOffJmpField) return false;                        // the contract
    if (!Rel32LandsOn(stub, replayField, stubVa, kMatyCallVa)) return false;
    return Rel32LandsOn(stub, jmpField, stubVa, kMatyResumeVa);
}

// The exact-ESP model of the emitted second stub: where the TWO argument pushes read from,
// where `add esp,8` and `popad`/`popfd` leave ESP, and where the replayed call's `ret 8`
// leaves it - the engine's own ESP at the resume. Returns 0, or a detail code.
int MatyStubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[128];
    const unsigned stubVa = 0x10000000u;
    const unsigned len = BuildMatyStub(code, stubVa);
    detail[0] = '\0';
    if (len != kMatyStubLength) {
        const char* m = "maty_stub_len_wrong";
        for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
        return 1;
    }
    const unsigned entryEsp = 0x00200000u;
    const unsigned blockBase = entryEsp - 4u - 32u;
    // 1. the GameInfo push reads the slot the CALL's arg1 sits in: after pushfd (4), pushad
    //    (32) and the root push (4), the entry ESP is at [esp+0x28] - and the root push
    //    before it reads the engine's own manager global, an absolute memory operand.
    {
        if (code[kMatyStubOffRootPush] != 0xFF || code[kMatyStubOffRootPush + 1] != 0x35) {
            const char* m = "maty_stub_root_push_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 2;
        }
        unsigned rootOperand = 0;
        for (unsigned k = 0; k < 4; ++k)
            rootOperand |= (unsigned)code[kMatyStubOffRootOperand + k] << (8 * k);
        if (rootOperand != kGameInfoRootVa) {
            const char* m = "maty_stub_root_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 2;
        }
        if (code[kMatyStubOffArgPush] != 0xFF || code[kMatyStubOffArgPush + 1] != 0x74 ||
            code[kMatyStubOffArgPush + 2] != 0x24) {
            const char* m = "maty_stub_arg_push_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 2;
        }
        const unsigned argDisp = (unsigned)code[kMatyStubOffArgDisp];
        // ESP after the root push is blockBase-4; the GameInfo must be read from there.
        if (argDisp != kMatyStubArgDisp ||
            (blockBase - 4u) + argDisp != entryEsp) {
            const char* m = "maty_stub_arg_slot_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 2;
        }
        if (kMatyStubArgDisp != 4u + 32u + 4u /* pushfd + pushad + the root push */) {
            const char* m = "maty_stub_arg_disp_constant_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 2;
        }
    }
    // 2. the two arguments sit at block-8..block-1 when the handler is called, and
    //    `add esp, 8` must bring ESP back to the block base.
    {
        if (blockBase - kMatyStubArgBytes + kMatyStubArgBytes != blockBase) {
            const char* m = "maty_stub_add_esp_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 3;
        }
        if (code[kMatyStubOffAddEsp] != 0x83 || code[kMatyStubOffAddEsp + 1] != 0xC4 ||
            code[kMatyStubOffAddEsp + 2] != (unsigned char)kMatyStubArgBytes) {
            const char* m = "maty_stub_cleanup_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 3;
        }
    }
    // 3. popad leaves ESP on the saved flags; popfd loads them AND restores the entry ESP.
    {
        if (code[kMatyStubOffPopad] != 0x61 || code[kMatyStubOffPopfd] != 0x9D) {
            const char* m = "maty_stub_restore_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 4;
        }
        if (blockBase + 32u != entryEsp - 4u || blockBase + 32u + 4u != entryEsp) {
            const char* m = "maty_stub_popad_esp_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 4;
        }
    }
    // 4. the replayed call is ONE instruction of five bytes whose field resolves to the
    //    engine's validator, and the `jmp` after it reaches the resume; the callee pops
    //    both arguments (`ret 8`), so the resume sees ESP = entry + 8 - what vanilla's
    //    continuation sees.
    {
        if (code[kMatyStubOffReplay] != 0xE8 || code[kMatyStubOffJmpResume] != 0xE9) {
            const char* m = "maty_stub_replay_or_jmp_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 5;
        }
        if (!Rel32LandsOn(code, kMatyStubOffReplayField, stubVa, kMatyCallVa) ||
            !Rel32LandsOn(code, kMatyStubOffJmpField, stubVa, kMatyResumeVa)) {
            const char* m = "maty_stub_fields_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 5;
        }
        if (kMatyStubOffReplay + 5u != kMatyStubOffJmpResume ||
            kMatyStubOffJmpResume + 5u != kMatyStubLength) {
            const char* m = "maty_stub_layout_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 5;
        }
        // the stub never touches the two argument slots the engine left, so the resume
        // (0x0045BA74) runs with ESP = entry + 8, exactly as after the engine's own call.
        if (entryEsp + 2u * kStubArgBytes != entryEsp + 8u) {
            const char* m = "maty_stub_resume_esp_wrong";
            for (unsigned i = 0; m[i] && i + 1 < cap; ++i) detail[i] = m[i], detail[i + 1] = '\0';
            return 5;
        }
    }
    return 0;
}

// --- the second site's install-time checks -----------------------------------
bool MatySiteBytesMatch() {
    return BytesMatch(kMatySiteVa, kMatySiteBytes, kMatySiteSteal);
}

bool MatyResumeIntact() {
    return BytesMatch(kMatyResumeVa, kMatyResumeBytes, sizeof(kMatyResumeBytes));
}

// The structural anchors of THIS path. They are not decoration: if any of them changes,
// the call's argument is no longer proven to be the GameInfo, the vector is no longer at
// +0xD60 of it, the callee is no longer the analysed validator, or the ordering proof
// (row site < builder copy < this call) no longer holds - and the install refuses instead
// of patching a build whose semantics moved.
bool MatyAnchorsIntact(unsigned* which) {
    struct Anchor { unsigned va; const unsigned char* want; unsigned len; };
    const Anchor a[] = {
        { kStartGameRootLoadVa,   kStartGameRootLoadBytes,   sizeof(kStartGameRootLoadBytes) },
        { kStartGameGiLeaVa,      kStartGameGiLeaBytes,      sizeof(kStartGameGiLeaBytes) },
        { kStartGameGiStoreVa,    kStartGameGiStoreBytes,    sizeof(kStartGameGiStoreBytes) },
        { kStartGameArgPushVa,    kStartGameArgPushBytes,    sizeof(kStartGameArgPushBytes) },
        { kModValidateEntryVa,    kModValidateEntryBytes,    sizeof(kModValidateEntryBytes) },
        { kModValidateVecLeaVa,   kModValidateVecLeaBytes,   sizeof(kModValidateVecLeaBytes) },
        { kModValidateRejectVa,   kModValidateRejectBytes,   sizeof(kModValidateRejectBytes) },
        { kModValidateRetVa,      kModValidateRetBytes,      sizeof(kModValidateRetBytes) },
        { kBuilderOptionCopyVa,   kBuilderOptionCopyBytes,   sizeof(kBuilderOptionCopyBytes) },
    };
    for (unsigned i = 0; i < sizeof(a) / sizeof(a[0]); ++i) {
        if (!BytesMatch(a[i].va, a[i].want, a[i].len)) {
            if (which) *which = a[i].va;
            return false;
        }
    }
    if (which) *which = 0;
    return true;
}

bool SoloValidateSiteBytesMatch() {
    return BytesMatch(kSoloValidateSiteVa, kSoloValidateSiteBytes, kSoloValidateSiteSteal);
}

bool SoloValidateAnchorsIntact(unsigned* which) {
    struct Anchor { unsigned va; const unsigned char* want; unsigned len; };
    const Anchor a[] = {
        { kSoloValidateCallReturnVa - 5u, kSoloValidateStartCallBytes,
          sizeof(kSoloValidateStartCallBytes) },
        { kSoloValidateResumeVa, kSoloValidateResumeBytes, sizeof(kSoloValidateResumeBytes) },
        { kSoloValidateFailVa, kSoloValidateFailBytes, sizeof(kSoloValidateFailBytes) },
    };
    for (unsigned i = 0u; i < sizeof(a) / sizeof(a[0]); ++i) {
        if (!BytesMatch(a[i].va, a[i].want, a[i].len)) {
            if (which) *which = a[i].va;
            return false;
        }
    }
    if (which) *which = 0u;
    return true;
}

bool HostRaceReaderSiteBytesMatch() {
    return BytesMatch(kHostRaceReaderSiteVa, kHostRaceReaderSiteBytes, kHostRaceReaderSiteSteal);
}

bool HostRaceReaderResumeIntact() {
    return BytesMatch(kHostRaceReaderResumeVa, kHostRaceReaderResumeBytes,
                      sizeof(kHostRaceReaderResumeBytes));
}

bool HostRaceReaderAnchorsIntact(unsigned* which) {
    struct Anchor { unsigned va; const unsigned char* want; unsigned len; };
    const Anchor anchors[] = {
        { kHostRaceHeaderCallVa, kHostRaceHeaderCallBytes, sizeof(kHostRaceHeaderCallBytes) },
        { kHostRacePayloadCallVa, kHostRacePayloadCallBytes, sizeof(kHostRacePayloadCallBytes) },
        { kHostRaceResolverKeyLoadVa, kHostRaceResolverKeyLoadBytes, sizeof(kHostRaceResolverKeyLoadBytes) },
        { kHostRaceResolverCallVa, kHostRaceResolverCallBytes, sizeof(kHostRaceResolverCallBytes) }
    };
    for (unsigned i = 0u; i < sizeof(anchors) / sizeof(anchors[0]); ++i) {
        if (!BytesMatch(anchors[i].va, anchors[i].want, anchors[i].len)) {
            if (which) *which = anchors[i].va;
            return false;
        }
    }
    if (which) *which = 0u;
    return true;
}

bool HostRaceRaceBeforeSiteBytesMatch() {
    return BytesMatch(kHostRaceRaceBeforeSiteVa, kHostRaceRaceBeforeSiteBytes,
                      sizeof(kHostRaceRaceBeforeSiteBytes));
}

bool HostRaceRaceRestoreSiteBytesMatch() {
    return BytesMatch(kHostRaceRaceRestoreSiteVa, kHostRaceRaceRestoreSiteBytes,
                      sizeof(kHostRaceRaceRestoreSiteBytes));
}

bool HostRaceRacePublishAnchorsIntact(unsigned* which) {
    struct Anchor { unsigned va; const unsigned char* want; unsigned len; };
    const Anchor anchors[] = {
        { kHostRaceRacePublishNameConsumerVa, kHostRaceRacePublishNameConsumerBytes,
          sizeof(kHostRaceRacePublishNameConsumerBytes) },
        { kHostRaceRacePublishIndexConsumerVa, kHostRaceRacePublishIndexConsumerBytes,
          sizeof(kHostRaceRacePublishIndexConsumerBytes) },
        { kHostRaceNativeRaceIdFromNameVa, kHostRaceNativeRaceIdFromNameBytes,
          sizeof(kHostRaceNativeRaceIdFromNameBytes) },
        { kHostRaceNativeRaceNameFromIdVa, kHostRaceNativeRaceNameFromIdBytes,
          sizeof(kHostRaceNativeRaceNameFromIdBytes) }
    };
    for (unsigned i = 0u; i < sizeof(anchors) / sizeof(anchors[0]); ++i) {
        if (!BytesMatch(anchors[i].va, anchors[i].want, anchors[i].len)) {
            if (which) *which = anchors[i].va;
            return false;
        }
    }
    if (which) *which = 0u;
    return true;
}

bool HostRaceReadUniqueSoloHostUid(unsigned table, unsigned count, unsigned* uidLo, unsigned* uidHi) {
    if (!uidLo || !uidHi || !table || count == 0u || count > kHostRaceMaxRows ||
        count > 0xFFFFFFFFu / kRowStride) return false;
    const unsigned span = count * kRowStride;
    if (table > 0xFFFFFFFFu - span || !PageCovers(table, span)) return false;
    unsigned occupied = 0u, foundLo = 0u, foundHi = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned candidate = table + i * kRowStride;
        unsigned lo = 0u, hi = 0u;
        if (!ReadU32(candidate + kRowUidLoOffset, &lo) ||
            !ReadU32(candidate + kRowUidHiOffset, &hi)) return false;
        if (lo == kHostRaceUnsetUid && hi == kHostRaceUnsetUid) continue;
        if (++occupied != 1u) return false;
        foundLo = lo;
        foundHi = hi;
    }
    if (occupied != 1u || (foundLo == kHostRaceUnsetUid && foundHi == kHostRaceUnsetUid)) return false;
    *uidLo = foundLo;
    *uidHi = foundHi;
    return true;
}

bool HostRaceReadSelectionVectorBounds(unsigned* pOut, unsigned* beginOut, unsigned* countOut,
                                  unsigned* sOut, const char** refusalOut) {
    unsigned manager = 0u, p = 0u, begin = 0u, end = 0u, s = 0u;
    unsigned char ready = 0u;
    if (refusalOut) *refusalOut = "selected_sbp_unavailable";
    if (!pOut || !beginOut || !countOut || !ReadU32(kHostRaceSelectionManagerGlobal, &manager) || !manager) {
        if (refusalOut) *refusalOut = "selection_manager_unavailable";
        return false;
    }
    if (manager > 0xFFFFFFFFu - 0x14u || !PageCovers(manager, 0x14u)) {
        if (refusalOut) *refusalOut = "selection_manager_range_unreadable";
        return false;
    }
    if (!ReadU8(manager + kHostRaceSelectionManagerReadyOffset, &ready)) {
        if (refusalOut) *refusalOut = "selection_manager_ready_unreadable";
        return false;
    }
    if (ready == 0u) {
        if (refusalOut) *refusalOut = "selection_manager_not_ready";
        return false;
    }
    if (!ReadU32(manager + kHostRaceSelectionVectorOffset, &p) || !p || !PageCovers(p, 0x10u)) {
        if (refusalOut) *refusalOut = "selection_vector_unavailable";
        return false;
    }
    if (!ReadU32(p, &begin) || !ReadU32(p + 4u, &end) ||
        !ReadU32(p + kHostRaceSelectionCurrentOffset, &s)) {
        if (refusalOut) *refusalOut = "selection_vector_bounds_unreadable";
        return false;
    }
    if (begin > end || (begin & 3u) != 0u || (end & 3u) != 0u ||
        ((end - begin) & 3u) != 0u) {
        if (refusalOut) *refusalOut = "selection_vector_bounds_invalid";
        return false;
    }
    const unsigned count = (end - begin) / 4u;
    if (count == 0u || count > kHostRaceMaxSelectionEntries) {
        if (refusalOut) *refusalOut = "selection_vector_count_out_of_bounds";
        return false;
    }
    const unsigned span = count * 4u;
    if (begin < 0x10000u || begin > 0xFFFFFFFFu - (span - 1u) || !PageCovers(begin, span)) {
        if (refusalOut) *refusalOut = "selection_vector_span_unreadable";
        return false;
    }
    *pOut = p;
    *beginOut = begin;
    *countOut = count;
    if (sOut) *sOut = s;
    if (refusalOut) *refusalOut = 0;
    return true;
}

bool HostRaceReadSelectedSbp(unsigned* pOut, unsigned* sOut, unsigned* sbpOut,
                        const char** refusalOut) {
    unsigned p = 0u, begin = 0u, count = 0u, s = 0u, sbp = 0u;
    if (!sOut || !sbpOut || !HostRaceReadSelectionVectorBounds(&p, &begin, &count, &s, refusalOut))
        return false;
    (void)begin;
    (void)count;
    if (!s || !PageCovers(s, 4u) || !ReadU32(s, &sbp) || !sbp || !PageCovers(sbp, 4u)) {
        if (refusalOut) *refusalOut = "selected_sbp_unavailable";
        return false;
    }
    *pOut = p;
    *sOut = s;
    *sbpOut = sbp;
    if (refusalOut) *refusalOut = 0;
    return true;
}

bool HostRaceReadTwoHumanOpenAiContext(HostRaceTwoHumanOpenAiContext* out, const char** refusalOut) {
    if (refusalOut) *refusalOut = "two_human_context_unavailable";
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    int ok = 0;
    if (g_productSessionTestOverride) {
        if (!g_hostRaceTwoHumanTestReader) return false;
        ok = g_hostRaceTwoHumanTestReader(out);
        if (ok && out->guestCount == 0u) out->guestCount = 1u;
    } else {
#if defined(LSS_UNIFIED_RUNTIME)
        lss::runtime::LastStandInterfaceProviderLease lease;
        if (lease.available() && lease.providers().query_multi_human_open_ai_heroes) {
            unsigned guestCount = 0u;
            unsigned guestHeroes[2] = { 0u, 0u };
            unsigned guestLos[2] = { 0u, 0u };
            unsigned guestHis[2] = { 0u, 0u };
            ok = lease.providers().query_multi_human_open_ai_heroes(
                &guestCount, &out->hostHeroIndex, guestHeroes,
                &out->hostUidLo, &out->hostUidHi, guestLos, guestHis);
            if (ok) {
                out->guestCount = guestCount;
                out->guestHeroIndex = guestHeroes[0];
                out->guestUidLo = guestLos[0];
                out->guestUidHi = guestHis[0];
                out->guestHeroIndex2 = guestHeroes[1];
                out->guestUidLo2 = guestLos[1];
                out->guestUidHi2 = guestHis[1];
            }
        } else if (lease.available() && lease.providers().query_two_human_open_ai_heroes) {
            ok = lease.providers().query_two_human_open_ai_heroes(
                &out->hostHeroIndex, &out->guestHeroIndex,
                &out->hostUidLo, &out->hostUidHi,
                &out->guestUidLo, &out->guestUidHi);
            if (ok) out->guestCount = 1u;
        } else {
            if (refusalOut) *refusalOut = "two_human_provider_missing";
            return false;
        }
#else
        return false;
#endif
    }
    auto validUid = [](unsigned lo, unsigned hi) -> bool {
        return !((lo == 0u && hi == 0u) || (lo == kHostRaceUnsetUid && hi == kHostRaceUnsetUid));
    };
    if (!ok || (out->guestCount != 1u && out->guestCount != 2u) ||
        out->hostHeroIndex >= kRaceCount || out->guestHeroIndex >= kRaceCount ||
        !validUid(out->hostUidLo, out->hostUidHi) ||
        !validUid(out->guestUidLo, out->guestUidHi) ||
        (out->hostUidLo == out->guestUidLo && out->hostUidHi == out->guestUidHi)) {
        if (refusalOut) *refusalOut = "two_human_context_invalid";
        return false;
    }
    if (out->guestCount == 2u) {
        if (out->guestHeroIndex2 >= kRaceCount ||
            !validUid(out->guestUidLo2, out->guestUidHi2) ||
            (out->guestUidLo2 == out->hostUidLo && out->guestUidHi2 == out->hostUidHi) ||
            (out->guestUidLo2 == out->guestUidLo && out->guestUidHi2 == out->guestUidHi)) {
            if (refusalOut) *refusalOut = "two_human_context_invalid";
            return false;
        }
    }
    if (refusalOut) *refusalOut = 0;
    return true;
}

bool HostRaceReadBoundedString(unsigned address, char* out, unsigned cap, unsigned* lengthOut);
bool HostRaceReadFunction(unsigned iat, unsigned* functionOut);
unsigned HostRaceCallFilename(unsigned function, unsigned group);

bool HostRaceReadHeroRecordByIndex(unsigned heroIndex, unsigned* pOut, unsigned* sOut,
                              unsigned* sbpOut, const char** refusalOut) {
    if (refusalOut) *refusalOut = "hero_record_lookup_failed";
    if (heroIndex >= kRaceCount || !pOut || !sOut || !sbpOut) return false;
    unsigned p = 0u, begin = 0u, count = 0u, filenameFn = 0u;
    if (!HostRaceReadSelectionVectorBounds(&p, &begin, &count, 0, refusalOut)) return false;
    if (!HostRaceReadFunction(kHostRacePbgGetFilenameIat, &filenameFn)) {
        if (refusalOut) *refusalOut = "resolver_api_unavailable";
        return false;
    }
    const char* const targetBlueprint = kHostRaceCanonicalHeroBlueprints[heroIndex];
    unsigned matchCount = 0u, matchedRec = 0u, matchedSbp = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        unsigned rec = 0u, sbp = 0u, filenameVa = 0u, filenameLen = 0u;
        char filename[kHostRaceStringCapacity];
        if (!ReadU32(begin + i * 4u, &rec) || !rec || !PageCovers(rec, 4u) ||
            !ReadU32(rec, &sbp) || !sbp || !PageCovers(sbp, 4u)) {
            if (refusalOut) *refusalOut = "selection_record_unreadable";
            return false;
        }
        filenameVa = HostRaceCallFilename(filenameFn, sbp);
        if (!HostRaceReadBoundedString(filenameVa, filename, sizeof(filename), &filenameLen)) continue;
        if (lstrcmpiA(filename, targetBlueprint) == 0) {
            ++matchCount;
            matchedRec = rec;
            matchedSbp = sbp;
        }
    }
    if (matchCount != 1u) {
        if (refusalOut) *refusalOut = matchCount == 0u
            ? "hero_blueprint_not_found" : "hero_blueprint_ambiguous";
        return false;
    }
    *pOut = p;
    *sOut = matchedRec;
    *sbpOut = matchedSbp;
    if (refusalOut) *refusalOut = 0;
    return true;
}

bool HostRaceReadTwoHumanTableHero(unsigned table, unsigned count, unsigned stride,
                              unsigned kindOffset, unsigned uidLoOffset, unsigned uidHiOffset,
                              unsigned row, const HostRaceTwoHumanOpenAiContext& ctx,
                              bool* isHumanOut, unsigned* heroIndexOut,
                              unsigned* uidLoOut, unsigned* uidHiOut,
                              const char** refusalOut) {
    if (isHumanOut) *isHumanOut = false;
    if (heroIndexOut) *heroIndexOut = 0u;
    if (uidLoOut) *uidLoOut = 0u;
    if (uidHiOut) *uidHiOut = 0u;
    unsigned hostRow = 0u, guestRow = 0u, guest2Row = 0u, occupied = 0u;
    const unsigned expectedOccupied = (ctx.guestCount == 2u) ? 3u : 2u;
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned candidate = table + i * stride;
        unsigned kind = 0u, lo = 0u, hi = 0u;
        if (!ReadU32(candidate + kindOffset, &kind) ||
            !ReadU32(candidate + uidLoOffset, &lo) ||
            !ReadU32(candidate + uidHiOffset, &hi)) {
            if (refusalOut) *refusalOut = "row_identity_unreadable";
            return false;
        }
        if (lo == kHostRaceUnsetUid && hi == kHostRaceUnsetUid) continue;
        ++occupied;
        if (kind != kHostRaceBuilderHumanKind) {
            if (refusalOut) *refusalOut = "playeruid_row_not_human";
            return false;
        }
        if (lo == ctx.hostUidLo && hi == ctx.hostUidHi) {
            if (hostRow != 0u) {
                if (refusalOut) *refusalOut = "duplicate_host_uid_row";
                return false;
            }
            hostRow = candidate;
        } else if (lo == ctx.guestUidLo && hi == ctx.guestUidHi) {
            if (guestRow != 0u) {
                if (refusalOut) *refusalOut = "duplicate_guest_uid_row";
                return false;
            }
            guestRow = candidate;
        } else if (ctx.guestCount == 2u && lo == ctx.guestUidLo2 && hi == ctx.guestUidHi2) {
            if (guest2Row != 0u) {
                if (refusalOut) *refusalOut = "duplicate_guest_uid_row";
                return false;
            }
            guest2Row = candidate;
        } else {
            if (refusalOut) *refusalOut = "unexpected_playeruid_row";
            return false;
        }
    }
    if (occupied != expectedOccupied || !hostRow || !guestRow ||
        (ctx.guestCount == 2u && !guest2Row)) {
        if (refusalOut) *refusalOut = "two_human_rows_missing";
        return false;
    }
    if (row == hostRow) {
        if (isHumanOut) *isHumanOut = true;
        if (heroIndexOut) *heroIndexOut = ctx.hostHeroIndex;
        if (uidLoOut) *uidLoOut = ctx.hostUidLo;
        if (uidHiOut) *uidHiOut = ctx.hostUidHi;
        if (refusalOut) *refusalOut = 0;
        return true;
    }
    if (row == guestRow) {
        if (isHumanOut) *isHumanOut = true;
        if (heroIndexOut) *heroIndexOut = ctx.guestHeroIndex;
        if (uidLoOut) *uidLoOut = ctx.guestUidLo;
        if (uidHiOut) *uidHiOut = ctx.guestUidHi;
        if (refusalOut) *refusalOut = 0;
        return true;
    }
    if (ctx.guestCount == 2u && row == guest2Row) {
        if (isHumanOut) *isHumanOut = true;
        if (heroIndexOut) *heroIndexOut = ctx.guestHeroIndex2;
        if (uidLoOut) *uidLoOut = ctx.guestUidLo2;
        if (uidHiOut) *uidHiOut = ctx.guestUidHi2;
        if (refusalOut) *refusalOut = 0;
        return true;
    }
    unsigned curLo = 0u, curHi = 0u;
    if (!ReadU32(row + uidLoOffset, &curLo) || !ReadU32(row + uidHiOffset, &curHi) ||
        curLo != kHostRaceUnsetUid || curHi != kHostRaceUnsetUid) {
        if (refusalOut) *refusalOut = "current_row_not_human_or_ai_placeholder";
        return false;
    }
    if (isHumanOut) *isHumanOut = false;
    if (refusalOut) *refusalOut = 0;
    return true;
}

struct HostRaceBuilderHostRowFacts {
    unsigned table;
    unsigned count;
    unsigned index;
    unsigned row;
    unsigned uidLo;
    unsigned uidHi;
};

bool HostRaceReadTwoHumanBuilderRow(unsigned frame, unsigned row, const HostRaceTwoHumanOpenAiContext& ctx,
                               HostRaceBuilderHostRowFacts* out, bool* isHumanOut,
                               unsigned* heroIndexOut, const char** refusalOut) {
    unsigned table = 0u, count = 0u, index = 0u;
    if (refusalOut) *refusalOut = "builder_frame_unreadable";
    if (!out || !isHumanOut || !heroIndexOut || !frame || frame < kHostRaceBuilderFrameRowsOffset ||
        frame < kHostRaceBuilderFrameIndexOffset || !row ||
        !PageCovers(frame - kHostRaceBuilderFrameRowsOffset, 12u) ||
        !ReadU32(frame - kHostRaceBuilderFrameRowsOffset, &table) ||
        !ReadU32(frame - kHostRaceBuilderFrameRowsOffset + 8u, &count) ||
        !ReadU32(frame - kHostRaceBuilderFrameIndexOffset, &index)) {
        return false;
    }
    if (refusalOut) *refusalOut = "builder_table_shape_invalid";
    if (!table || (table & 3u) != 0u || count == 0u || count > kHostRaceMaxRows ||
        index >= count || count > 0xFFFFFFFFu / kHostRaceBuilderRowStride) {
        return false;
    }
    const unsigned span = count * kHostRaceBuilderRowStride;
    if (table > 0xFFFFFFFFu - span || !PageCovers(table, span)) {
        if (refusalOut) *refusalOut = "builder_table_unreadable";
        return false;
    }
    const unsigned indexedRow = table + index * kHostRaceBuilderRowStride;
    if (indexedRow != row || row < table || row >= table + span ||
        ((row - table) % kHostRaceBuilderRowStride) != 0u ||
        !PageCovers(row, kHostRaceBuilderRowStride)) {
        if (refusalOut) *refusalOut = "builder_current_row_mismatch";
        return false;
    }
    unsigned uidLo = 0u, uidHi = 0u;
    if (!HostRaceReadTwoHumanTableHero(
            table, count, kHostRaceBuilderRowStride,
            kHostRaceBuilderRowKindOffset, kHostRaceBuilderRowUidLoOffset, kHostRaceBuilderRowUidHiOffset,
            row, ctx, isHumanOut, heroIndexOut, &uidLo, &uidHi, refusalOut)) {
        return false;
    }
    out->table = table;
    out->count = count;
    out->index = index;
    out->row = row;
    out->uidLo = uidLo;
    out->uidHi = uidHi;
    if (refusalOut) *refusalOut = 0;
    return true;
}

const char* HostRaceAiCensusSourceName(unsigned source) {
    return source == kHostRaceAiCensusPublisher ? "publisher" : "reader";
}

void HostRaceAiCensusLockLost(unsigned source, unsigned generation,
                         const LssSessionStateV1* session, unsigned frame, unsigned table) {
    InterlockedIncrement(&g_hostRaceAiCensusLockLosses);
    if (InterlockedCompareExchange(&g_hostRaceAiCensusLockLossLogged, 1, 0) == 0)
        Log("HOST_RACE_AI_CENSUS_LOSS reason=registry_busy source=%s generation=%u freeze_generation=%u "
            "mode=%u phase=%u start_kind=%u suppression_witness=lss_start_state_external "
            "frame=0x%08X "
            "table=0x%08X tid=%u", HostRaceAiCensusSourceName(source), generation,
            session ? session->freeze_generation : 0u,
            session ? session->global_mode : 0xFFFFFFFFu,
            session ? session->phase : 0xFFFFFFFFu,
            session ? session->start_kind : 0xFFFFFFFFu,
            frame, table, GetCurrentThreadId());
}

int HostRaceAiCensusFindOrAddGeneration(unsigned generation) {
    for (unsigned i = 0u; i < kHostRaceAiCensusMaxGenerations; ++i)
        if (g_hostRaceAiCensusBudgets[i].generation == generation) return (int)i;
    if (g_hostRaceAiCensusBudgetCount >= kHostRaceAiCensusMaxGenerations) return -1;
    for (unsigned i = 0u; i < kHostRaceAiCensusMaxGenerations; ++i) {
        if (g_hostRaceAiCensusBudgets[i].generation == 0u) {
            g_hostRaceAiCensusBudgets[i].generation = generation;
            ++g_hostRaceAiCensusBudgetCount;
            return (int)i;
        }
    }
    return -1;
}

bool HostRaceAiCensusShouldLogRefusal(unsigned source, unsigned generation,
                                 const LssSessionStateV1* session,
                                 unsigned frame, unsigned table) {
    if (InterlockedCompareExchange(&g_hostRaceAiCensusLock, 1, 0) != 0) {
        HostRaceAiCensusLockLost(source, generation, session, frame, table);
        return false;
    }
    bool shouldLog = false;
    const int budgetIndex = HostRaceAiCensusFindOrAddGeneration(generation);
    if (budgetIndex < 0) {
        if (!g_hostRaceAiCensusOverflowRefusalLogged[source]) {
            g_hostRaceAiCensusOverflowRefusalLogged[source] = 1u;
            shouldLog = true;
        }
    } else {
        HostRaceAiCensusBudget* budget = &g_hostRaceAiCensusBudgets[budgetIndex];
        const unsigned bit = 1u << source;
        if (!(budget->refusalLoggedMask & bit)) {
            budget->refusalLoggedMask |= bit;
            shouldLog = true;
        }
    }
    InterlockedExchange(&g_hostRaceAiCensusLock, 0);
    return shouldLog;
}

void HostRaceAiCensusRefuse(unsigned source, unsigned generation,
                       const LssSessionStateV1* session, unsigned frame,
                       unsigned table, unsigned count, unsigned currentIndex,
                       unsigned row, unsigned status, const char* reason,
                       unsigned rowIndex) {
    InterlockedIncrement(&g_hostRaceAiCensusRefusals);
    if (HostRaceAiCensusShouldLogRefusal(source, generation, session, frame, table)) {
        InterlockedIncrement(&g_hostRaceAiCensusRefusalLines);
        Log("HOST_RACE_AI_CENSUS_REFUSE source=%s generation=%u freeze_generation=%u "
            "mode=%u phase=%u start_kind=%u suppression_witness=lss_start_state_external "
            "tid=%u frame=0x%08X "
            "table=0x%08X count=%u current_index=%u current_row=0x%08X "
            "header_status=0x%08X row_index=%u reason=%s",
            HostRaceAiCensusSourceName(source), generation,
            session ? session->freeze_generation : 0u,
            session ? session->global_mode : 0xFFFFFFFFu,
            session ? session->phase : 0xFFFFFFFFu,
            session ? session->start_kind : 0xFFFFFFFFu,
            GetCurrentThreadId(), frame, table, count, currentIndex, row, status, rowIndex,
            reason ? reason : "unknown");
    } else {
        InterlockedIncrement(&g_hostRaceAiCensusRefusalSuppressed);
    }
}

void HostRaceAiCensusCap(unsigned source, unsigned generation,
                    const LssSessionStateV1* session, unsigned frame,
                    unsigned table, unsigned count, unsigned currentIndex,
                    unsigned row, unsigned status, const char* reason) {
    InterlockedIncrement(&g_hostRaceAiCensusCaps);
    if (InterlockedCompareExchange(&g_hostRaceAiCensusLock, 1, 0) != 0) {
        HostRaceAiCensusLockLost(source, generation, session, frame, table);
        InterlockedIncrement(&g_hostRaceAiCensusCapSuppressed);
        return;
    }
    bool shouldLog = false;
    const int budgetIndex = HostRaceAiCensusFindOrAddGeneration(generation);
    if (budgetIndex < 0) {
        if (!g_hostRaceAiCensusOverflowCapLogged[source]) {
            g_hostRaceAiCensusOverflowCapLogged[source] = 1u;
            shouldLog = true;
        }
    } else {
        HostRaceAiCensusBudget* budget = &g_hostRaceAiCensusBudgets[budgetIndex];
        const unsigned bit = 1u << source;
        if (!(budget->capLoggedMask & bit)) {
            budget->capLoggedMask |= bit;
            shouldLog = true;
        }
    }
    InterlockedExchange(&g_hostRaceAiCensusLock, 0);
    if (shouldLog) {
        InterlockedIncrement(&g_hostRaceAiCensusCapLines);
        Log("HOST_RACE_AI_CENSUS_CAP source=%s generation=%u freeze_generation=%u "
            "mode=%u phase=%u start_kind=%u suppression_witness=lss_start_state_external "
            "tid=%u frame=0x%08X "
            "table=0x%08X count=%u current_index=%u current_row=0x%08X "
            "header_status=0x%08X reason=%s",
            HostRaceAiCensusSourceName(source), generation,
            session ? session->freeze_generation : 0u,
            session ? session->global_mode : 0xFFFFFFFFu,
            session ? session->phase : 0xFFFFFFFFu,
            session ? session->start_kind : 0xFFFFFFFFu,
            GetCurrentThreadId(), frame, table, count, currentIndex, row, status,
            reason ? reason : "unknown");
    } else {
        InterlockedIncrement(&g_hostRaceAiCensusCapSuppressed);
    }
}

// Returns 1 for each admitted callback (including repeated table pointers), -1 when the
// generation/callback budget is exhausted, or -2 if the shared registry lock is lost.
int HostRaceAiCensusReserveCallback(unsigned source, unsigned generation, unsigned frame,
                               const LssSessionStateV1* session, unsigned table,
                               unsigned count, unsigned currentIndex,
                               unsigned row, unsigned status, unsigned* captureIdOut) {
    if (captureIdOut) *captureIdOut = 0u;
    if (InterlockedCompareExchange(&g_hostRaceAiCensusLock, 1, 0) != 0) {
        HostRaceAiCensusLockLost(source, generation, session, frame, table);
        return -2;
    }
    int result = -1;
    bool newTableKey = false;
    const char* capReason = 0;
    const int budgetIndex = HostRaceAiCensusFindOrAddGeneration(generation);
    if (budgetIndex < 0) {
        capReason = "generation_budget";
    } else {
        HostRaceAiCensusBudget* budget = &g_hostRaceAiCensusBudgets[budgetIndex];
        if (budget->callbackCount[source] >= kHostRaceAiCensusMaxCallbacksPerSource) {
            capReason = "callback_budget_8_per_source_generation";
        } else {
            ++budget->callbackCount[source];
            result = 1;
        }
        // Keep the compatibility table_keys metric truthful while never using pointer
        // equality to suppress a callback or to claim equal tuple contents.
        if (result == 1) {
            if (captureIdOut)
                *captureIdOut = (unsigned)InterlockedIncrement(&g_hostRaceAiCensusCaptureSequence);
            bool known = false;
            for (unsigned i = 0u; i < budget->tableCount[source]; ++i) {
                if (budget->tables[source][i] == table) {
                    known = true;
                    break;
                }
            }
            if (!known && budget->tableCount[source] < kHostRaceAiCensusMaxCallbacksPerSource) {
                budget->tables[source][budget->tableCount[source]++] = table;
                newTableKey = true;
            }
        }
    }
    InterlockedExchange(&g_hostRaceAiCensusLock, 0);
    if (capReason) {
        HostRaceAiCensusCap(source, generation, session, frame, table, count, currentIndex,
                       row, status, capReason);
    } else if (newTableKey) {
        InterlockedIncrement(&g_hostRaceAiCensusTableKeys);
    }
    return result;
}

bool HostRaceAiCensusSnapshotForLog(const LssSessionStateV1* state) {
    // Diagnostic gate only. Session ABI V1 has no separate public-suppression bit;
    // a fresh same-PID/generation LSS UI START_STATE witness is joined externally.
    return g_productSessionRequired == 1u && state &&
           state->abi_version == LSS_SESSION_STATE_ABI_V1 &&
           state->struct_size >= (LssU32)sizeof(*state) &&
           state->phase == LSS_SESSION_FROZEN && state->start_kind == LSS_START_LOCAL &&
           state->global_mode == LSS_MODE_AI && state->generation != 0u &&
           state->generation == state->freeze_generation &&
           (state->validity & (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID)) ==
               (LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID) &&
           LssProductSessionSnapshotShapeValidV1(state);
}

void HostRaceRecordAiNativeTableCensus(unsigned source, unsigned frame, unsigned row,
                                  unsigned headerStatus,
                                  const LssSessionStateV1* session) {
#if defined(LSS_UNIFIED_RUNTIME)
    // This separate table census feeds only its own diagnostic budgets/counters
    // and log records; session, native identity and repair decisions are outside.
    if (!lss::runtime::LastStandDiagnostics().ShouldLog() &&
        !lss::runtime::LastStandDiagnostics().DeveloperProbesEnabled()) return;
#endif
    if (source >= kHostRaceAiCensusSourceCount || !HostRaceAiCensusSnapshotForLog(session)) return;
    const unsigned generation = session->generation;
    InterlockedIncrement(&g_hostRaceAiCensusCalls[source]);

    unsigned table = 0u, count = 0u, currentIndex = 0xFFFFFFFFu;
    const unsigned stride = source == kHostRaceAiCensusPublisher ? kHostRaceBuilderRowStride : kRowStride;
    if (source == kHostRaceAiCensusPublisher) {
        if (!frame || frame < kHostRaceBuilderFrameRowsOffset ||
            frame < kHostRaceBuilderFrameIndexOffset ||
            !PageCovers(frame - kHostRaceBuilderFrameRowsOffset, 12u) ||
            !ReadU32(frame - kHostRaceBuilderFrameRowsOffset, &table) ||
            !ReadU32(frame - kHostRaceBuilderFrameRowsOffset + 8u, &count) ||
            !ReadU32(frame - kHostRaceBuilderFrameIndexOffset, &currentIndex)) {
            HostRaceAiCensusRefuse(source, generation, session, frame, table, count, currentIndex,
                              row, headerStatus, "publisher_frame_fields_unreadable", 0xFFFFFFFFu);
            return;
        }
    } else {
        if (!frame || frame < kHostRaceFrameTableBeginOffset ||
            frame < kHostRaceFrameTableCountOffset ||
            !PageCovers(frame - kHostRaceFrameTableBeginOffset, 4u) ||
            !PageCovers(frame - kHostRaceFrameTableCountOffset, 4u) ||
            !ReadU32(frame - kHostRaceFrameTableBeginOffset, &table) ||
            !ReadU32(frame - kHostRaceFrameTableCountOffset, &count)) {
            HostRaceAiCensusRefuse(source, generation, session, frame, table, count, currentIndex,
                              row, headerStatus, "reader_frame_fields_unreadable", 0xFFFFFFFFu);
            return;
        }
    }
    if (count == 0u || count > kHostRaceMaxRows || count > 0xFFFFFFFFu / stride) {
        HostRaceAiCensusRefuse(source, generation, session, frame, table, count, currentIndex,
                          row, headerStatus, "native_table_count_invalid", 0xFFFFFFFFu);
        return;
    }
    if (count > kHostRaceAiCensusMaxRows) {
        HostRaceAiCensusCap(source, generation, session, frame, table, count, currentIndex,
                       row, headerStatus, "native_party_row_limit_3");
        return;
    }
    const unsigned span = count * stride;
    if (!table || (table & 3u) != 0u || table > 0xFFFFFFFFu - span ||
        !PageCovers(table, span)) {
        HostRaceAiCensusRefuse(source, generation, session, frame, table, count, currentIndex,
                          row, headerStatus, "native_table_unreadable", 0xFFFFFFFFu);
        return;
    }
    if (source == kHostRaceAiCensusPublisher) {
        if (currentIndex >= count) {
            HostRaceAiCensusRefuse(source, generation, session, frame, table, count, currentIndex,
                              row, headerStatus, "publisher_current_index_out_of_range", 0xFFFFFFFFu);
            return;
        }
    } else {
        if (!row || row < table || row >= table + span ||
            ((row - table) % stride) != 0u) {
            HostRaceAiCensusRefuse(source, generation, session, frame, table, count, currentIndex,
                              row, headerStatus, "reader_current_row_not_in_table", 0xFFFFFFFFu);
            return;
        }
        currentIndex = (row - table) / stride;
    }

    unsigned captureId = 0u;
    const int reservation = HostRaceAiCensusReserveCallback(source, generation, frame, session, table,
        count, currentIndex, row, headerStatus, &captureId);
    if (reservation < 1) return;

    unsigned selectedP = 0u, selectedRecord = 0u, selectedSbp = 0u;
    const char* selectionReason = 0;
    const unsigned selectionOk = HostRaceReadSelectedSbp(&selectedP, &selectedRecord,
                                                    &selectedSbp, &selectionReason) ? 1u : 0u;
    const unsigned indexRowMatch = source == kHostRaceAiCensusPublisher
        ? (table + currentIndex * stride == row ? 1u : 0u) : 1u;
    const unsigned threadId = GetCurrentThreadId();
    InterlockedIncrement(&g_hostRaceAiCensusBegins);
    Log("HOST_RACE_AI_CENSUS_BEGIN source=%s generation=%u capture_id=%u freeze_generation=%u mode=%u phase=%u start_kind=%u "
        "suppression_witness=lss_start_state_external tid=%u frame=0x%08X table=0x%08X count=%u "
        "current_index=%u current_row=0x%08X index_row_match=%u header_status=0x%08X "
        "selection_ok=%u selected_p=0x%08X selected_s=0x%08X selected_sbp=0x%08X "
        "selection_reason=%s",
        HostRaceAiCensusSourceName(source), generation, captureId, session->freeze_generation,
        session->global_mode, session->phase,
        session->start_kind, threadId, frame, table, count, currentIndex, row,
        indexRowMatch, headerStatus, selectionOk, selectedP, selectedRecord, selectedSbp,
        selectionReason ? selectionReason : "none");

    for (unsigned i = 0u; i < count; ++i) {
        const unsigned candidate = table + i * stride;
        unsigned kind = 0xFFFFFFFFu, uidLo = 0xFFFFFFFFu, uidHi = 0xFFFFFFFFu;
        const unsigned readable = PageCovers(candidate, 0x10u) &&
            ReadU32(candidate + (source == kHostRaceAiCensusPublisher
                                     ? kHostRaceBuilderRowKindOffset : kRowKindOffset), &kind) &&
            ReadU32(candidate + (source == kHostRaceAiCensusPublisher
                                     ? kHostRaceBuilderRowUidLoOffset : kRowUidLoOffset), &uidLo) &&
            ReadU32(candidate + (source == kHostRaceAiCensusPublisher
                                     ? kHostRaceBuilderRowUidHiOffset : kRowUidHiOffset), &uidHi) ? 1u : 0u;
        const unsigned isCurrent = i == currentIndex ? 1u : 0u;
        const unsigned pointerMatch = candidate == row ? 1u : 0u;
        InterlockedIncrement(&g_hostRaceAiCensusRows);
        Log("HOST_RACE_AI_CENSUS_ROW source=%s generation=%u capture_id=%u table=0x%08X row_index=%u "
            "kind=0x%08X player_uid=%08X:%08X is_current=%u pointer_match=%u readable=%u",
            HostRaceAiCensusSourceName(source), generation, captureId, table, i, kind, uidLo, uidHi,
            isCurrent, pointerMatch, readable);
        if (!readable) {
            HostRaceAiCensusRefuse(source, generation, session, frame, table, count, currentIndex,
                              row, headerStatus, "row_identity_unreadable", i);
            return;
        }
    }
    InterlockedIncrement(&g_hostRaceAiCensusEnds);
    Log("HOST_RACE_AI_CENSUS_END source=%s generation=%u capture_id=%u table=0x%08X rows=%u readable=1",
        HostRaceAiCensusSourceName(source), generation, captureId, table, count);
}

bool HostRaceReadBoundedString(unsigned address, char* out, unsigned cap, unsigned* lengthOut) {
    if (!address || !out || cap < 2u) return false;
    unsigned n = 0u;
    for (; n < cap; ++n) {
        unsigned char value = 0u;
        if (address > 0xFFFFFFFFu - n || !ReadU8(address + n, &value)) return false;
        out[n] = (char)value;
        if (value == 0u) {
            if (n == 0u) return false;
            if (lengthOut) *lengthOut = n;
            return true;
        }
    }
    out[cap - 1u] = '\0';
    return false;
}

bool HostRaceContainsBytes(const char* haystack, unsigned haystackLen,
                      const char* needle, unsigned needleLen) {
    if (!haystack || !needle || needleLen == 0u || needleLen > haystackLen) return false;
    for (unsigned i = 0u; i + needleLen <= haystackLen; ++i) {
        unsigned j = 0u;
        while (j < needleLen && haystack[i + j] == needle[j]) ++j;
        if (j == needleLen) return true;
    }
    return false;
}

bool HostRaceReadFunction(unsigned iat, unsigned* functionOut) {
    unsigned function = 0u;
    if (!functionOut || !ReadU32(iat, &function) || !function || !PageCovers(function, 1u))
        return false;
    *functionOut = function;
    return true;
}

unsigned HostRaceCallGroupManager(unsigned function) {
    unsigned result = 0u;
    __asm__ __volatile__("call *%1"
                         : "=&a"(result) : "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

// These handoffs match 0x007A0150: F88130 is the zero-argument manager singleton;
// F880B4 takes manager in ECX plus type=4 on stack; F88134 takes manager in ECX plus
// type=4,index on stack. Both methods clean their own stack arguments. GetRaceBag takes
// its group in ESI. The checked resolver takes key in EAX and P on stack (ret 4).
unsigned HostRaceCallGroupCount(unsigned function, unsigned manager) {
    unsigned result = 0u;
    __asm__ __volatile__("pushl $4\n\tmovl %1, %%ecx\n\tcall *%2"
                         : "=&a"(result) : "r"(manager), "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

unsigned HostRaceCallGroupAt(unsigned function, unsigned manager, unsigned index) {
    unsigned result = 0u;
    __asm__ __volatile__("pushl %2\n\tpushl $4\n\tmovl %1, %%ecx\n\tcall *%3"
                         : "=&a"(result) : "r"(manager), "r"(index), "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

unsigned HostRaceCallRaceBag(unsigned function, unsigned group) {
    unsigned result = 0u;
    __asm__ __volatile__("movl %2, %%eax\n\tpushl %%esi\n\tmovl %1, %%esi\n\tcall *%%eax\n\tpopl %%esi"
                         : "=&a"(result) : "r"(group), "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

unsigned HostRaceCallFilename(unsigned function, unsigned group) {
    unsigned result = 0u;
    __asm__ __volatile__("movl %1, %%ecx\n\tcall *%2"
                         : "=&a"(result) : "r"(group), "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

unsigned HostRaceCallNativeResolver(unsigned key, unsigned p) {
    unsigned result = 0u;
    unsigned function = kHostRaceNativeResolverVa;
    __asm__ __volatile__("movl %3, %%ecx\n\tpushl %2\n\tmovl %1, %%eax\n\tcall *%%ecx"
                         : "=&a"(result) : "r"(key), "r"(p), "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

unsigned HostRaceCallNativeRaceIdFromName(unsigned raceName) {
    unsigned result = 0u;
    unsigned function = kHostRaceNativeRaceIdFromNameVa;
    __asm__ __volatile__("movl %2, %%ecx\n\tpushl %1\n\tcall *%%ecx"
                         : "=&a"(result) : "r"(raceName), "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

unsigned HostRaceCallNativeRaceNameFromId(unsigned key) {
    unsigned result = 0u;
    unsigned function = kHostRaceNativeRaceNameFromIdVa;
    __asm__ __volatile__("movl %2, %%ecx\n\tmovl %1, %%eax\n\tcall *%%ecx"
                         : "=&a"(result) : "r"(key), "r"(function)
                         : "ecx", "edx", "memory", "cc");
    return result;
}

bool HostRaceDeriveUniqueResolverKey(unsigned p, unsigned selectedRecord, unsigned sbp, unsigned* keyOut,
                                unsigned* groupIndexOut, unsigned* resolvedOut,
                                unsigned* bagOut, const char** refusalOut) {
    unsigned groupListFn = 0u, countFn = 0u, groupFn = 0u, filenameFn = 0u;
    unsigned groupManager = 0u, groupCount = 0u, filenameVa = 0u, filenameLen = 0u;
    char filename[kHostRaceStringCapacity];
    if (refusalOut) *refusalOut = "resolver_inverse_unresolved";
    if (bagOut) *bagOut = 0u;
    if (!keyOut || !groupIndexOut || !resolvedOut || !p || !selectedRecord || !sbp ||
        !HostRaceReadFunction(kHostRacePbgGroupSetIat, &groupListFn) ||
        !HostRaceReadFunction(kHostRacePbgGroupCountIat, &countFn) ||
        !HostRaceReadFunction(kHostRacePbgGetGroupIat, &groupFn) ||
        !HostRaceReadFunction(kHostRacePbgGetFilenameIat, &filenameFn) ||
        !PageCovers(kHostRaceGetRaceBagVa, 1u)) {
        if (refusalOut) *refusalOut = "resolver_api_unavailable";
        return false;
    }
    groupManager = HostRaceCallGroupManager(groupListFn);
    if (!groupManager || !PageCovers(groupManager, 4u)) {
        if (refusalOut) *refusalOut = "race_group_manager_unavailable";
        return false;
    }
    groupCount = HostRaceCallGroupCount(countFn, groupManager);
    if (groupCount == 0u || groupCount > kHostRaceMaxRaceGroups) {
        if (refusalOut) *refusalOut = "race_group_count_out_of_bounds";
        return false;
    }
    filenameVa = HostRaceCallFilename(filenameFn, sbp);
    if (!HostRaceReadBoundedString(filenameVa, filename, sizeof(filename), &filenameLen)) {
        if (refusalOut) *refusalOut = "selected_filename_malformed";
        return false;
    }

    unsigned matchCount = 0u, key = 0u, matchIndex = 0u, matchedBag = 0u;
    for (unsigned i = 0u; i < groupCount; ++i) {
        const unsigned group = HostRaceCallGroupAt(groupFn, groupManager, i);
        if (!group || !PageCovers(group, 4u)) {
            if (refusalOut) *refusalOut = "race_group_malformed";
            return false;
        }
        const unsigned bag = HostRaceCallRaceBag(kHostRaceGetRaceBagVa, group);
        if (!bag || bag > 0xFFFFFFFFu - 0x74u || !PageCovers(bag, 0x74u)) {
            if (refusalOut) *refusalOut = "race_bag_malformed";
            return false;
        }
        unsigned candidateKey = 0u, raceNameLen = 0u;
        const unsigned raceNameVa = bag + 0x70u;
        char raceName[kHostRaceStringCapacity];
        if (!ReadU32(bag + 0x54u, &candidateKey) ||
            !HostRaceReadBoundedString(raceNameVa, raceName, sizeof(raceName), &raceNameLen)) {
            if (refusalOut) *refusalOut = "race_name_malformed";
            if (g_hostRaceRaceNeedleRefusalLogs < 16u) {
                ++g_hostRaceRaceNeedleRefusalLogs;
                Log("HOST_RACE_RACE_NEEDLE_REFUSE group_index=%u race_bag=0x%08X needle=0x%08X representation=inline_cstr_plus_70",
                    i, bag, raceNameVa);
            }
            return false;
        }
        if (HostRaceContainsBytes(filename, filenameLen, raceName, raceNameLen)) {
            ++matchCount;
            key = candidateKey;
            matchIndex = i;
            matchedBag = bag;
            if (matchCount > 1u) {
                if (refusalOut) *refusalOut = "race_key_ambiguous";
                return false;
            }
        }
    }
    if (matchCount != 1u) {
        if (refusalOut) *refusalOut = "race_key_no_match";
        return false;
    }
    if (key == kHostRaceUnsetUid) {
        if (refusalOut) *refusalOut = "race_key_unset";
        return false;
    }
    const unsigned resolved = HostRaceCallNativeResolver(key, p);
    unsigned resolvedSbp = 0u;
    if (resolved != selectedRecord) {
        if (refusalOut) *refusalOut = "native_resolver_record_mismatch";
        return false;
    }
    if (!ReadU32(resolved, &resolvedSbp) || resolvedSbp != sbp) {
        if (refusalOut) *refusalOut = "native_resolver_sbp_mismatch";
        return false;
    }
    *keyOut = key;
    *groupIndexOut = matchIndex;
    *resolvedOut = resolved;
    if (bagOut) *bagOut = matchedBag;
    if (refusalOut) *refusalOut = 0;
    return true;
}

bool HostRaceReadUniqueBuilderHostRow(unsigned frame, unsigned row,
                                 HostRaceBuilderHostRowFacts* out, const char** refusalOut) {
    unsigned table = 0u, count = 0u, index = 0u;
    if (refusalOut) *refusalOut = "builder_frame_unreadable";
    if (!out || !frame || frame < kHostRaceBuilderFrameRowsOffset ||
        frame < kHostRaceBuilderFrameIndexOffset || !row ||
        !PageCovers(frame - kHostRaceBuilderFrameRowsOffset, 12u) ||
        !ReadU32(frame - kHostRaceBuilderFrameRowsOffset, &table) ||
        !ReadU32(frame - kHostRaceBuilderFrameRowsOffset + 8u, &count) ||
        !ReadU32(frame - kHostRaceBuilderFrameIndexOffset, &index)) return false;
    if (refusalOut) *refusalOut = "builder_table_shape_invalid";
    if (!table || (table & 3u) != 0u || count == 0u || count > kHostRaceMaxRows ||
        index >= count || count > 0xFFFFFFFFu / kHostRaceBuilderRowStride) return false;
    const unsigned span = count * kHostRaceBuilderRowStride;
    if (table > 0xFFFFFFFFu - span || !PageCovers(table, span)) {
        if (refusalOut) *refusalOut = "builder_table_unreadable";
        return false;
    }
    const unsigned indexedRow = table + index * kHostRaceBuilderRowStride;
    if (indexedRow != row || row < table || row >= table + span ||
        ((row - table) % kHostRaceBuilderRowStride) != 0u ||
        !PageCovers(row, kHostRaceBuilderRowStride)) {
        if (refusalOut) *refusalOut = "builder_current_row_mismatch";
        return false;
    }
    unsigned currentKind = 0u, currentLo = 0u, currentHi = 0u;
    if (!ReadU32(row + kHostRaceBuilderRowKindOffset, &currentKind) ||
        !ReadU32(row + kHostRaceBuilderRowUidLoOffset, &currentLo) ||
        !ReadU32(row + kHostRaceBuilderRowUidHiOffset, &currentHi)) {
        if (refusalOut) *refusalOut = "builder_row_identity_unreadable";
        return false;
    }
    unsigned occupied = 0u, hostRow = 0u, hostIndex = 0u;
    unsigned hostKind = 0u, hostLo = 0u, hostHi = 0u;
    for (unsigned i = 0u; i < count; ++i) {
        const unsigned candidate = table + i * kHostRaceBuilderRowStride;
        unsigned kind = 0u, candidateLo = 0u, candidateHi = 0u;
        if (!ReadU32(candidate + kHostRaceBuilderRowKindOffset, &kind) ||
            !ReadU32(candidate + kHostRaceBuilderRowUidLoOffset, &candidateLo) ||
            !ReadU32(candidate + kHostRaceBuilderRowUidHiOffset, &candidateHi)) {
            if (refusalOut) *refusalOut = "builder_row_identity_unreadable";
            return false;
        }
        // The native local/session UID at 0x012BD840 is not this table's
        // PlayerUID. Skip exact -1:-1 rows: kind 0 also carries empty placeholders.
        if (candidateLo == kHostRaceUnsetUid && candidateHi == kHostRaceUnsetUid) continue;
        if (++occupied > 1u) {
            if (g_hostRaceRacePublishRowScanLogs < 8u) {
                ++g_hostRaceRacePublishRowScanLogs;
                Log("HOST_RACE_RACE_PUBLISH_ROW_SCAN_REFUSE reason=multiple_playeruid_rows frame=0x%08X "
                    "table=0x%08X count=%u current_index=%u current_row=0x%08X "
                    "current_kind=%u current_uid=%08X:%08X first_index=%u first_kind=%u "
                    "first_uid=%08X:%08X candidate_index=%u candidate_kind=%u "
                    "candidate_uid=%08X:%08X",
                    frame, table, count, index, row, currentKind, currentLo, currentHi,
                    hostIndex, hostKind, hostLo, hostHi, i, kind, candidateLo, candidateHi);
            }
            if (refusalOut) *refusalOut = "multiple_playeruid_rows";
            return false;
        }
        hostRow = candidate;
        hostIndex = i;
        hostKind = kind;
        hostLo = candidateLo;
        hostHi = candidateHi;
        if (kind != kHostRaceBuilderHumanKind) {
            if (g_hostRaceRacePublishRowScanLogs < 8u) {
                ++g_hostRaceRacePublishRowScanLogs;
                Log("HOST_RACE_RACE_PUBLISH_ROW_SCAN_REFUSE reason=playeruid_row_not_human frame=0x%08X "
                    "table=0x%08X count=%u current_index=%u current_row=0x%08X "
                    "current_kind=%u current_uid=%08X:%08X candidate_index=%u "
                    "candidate_kind=%u candidate_uid=%08X:%08X",
                    frame, table, count, index, row, currentKind, currentLo, currentHi,
                    i, kind, candidateLo, candidateHi);
            }
            if (refusalOut) *refusalOut = "playeruid_row_not_human";
            return false;
        }
    }
    if (occupied != 1u || hostRow != row) {
        if (g_hostRaceRacePublishRowScanLogs < 8u) {
            ++g_hostRaceRacePublishRowScanLogs;
            Log("HOST_RACE_RACE_PUBLISH_ROW_SCAN_REFUSE reason=current_row_not_unique_playeruid_host "
                "frame=0x%08X table=0x%08X count=%u current_index=%u current_row=0x%08X "
                "current_kind=%u current_uid=%08X:%08X candidate_index=%u "
                "candidate_kind=%u candidate_uid=%08X:%08X occupied=%u",
                frame, table, count, index, row, currentKind, currentLo, currentHi,
                hostIndex, hostKind, hostLo, hostHi, occupied);
        }
        if (refusalOut) *refusalOut = occupied == 0u
            ? "unique_playeruid_host_row_missing" : "current_row_not_unique_playeruid_host";
        return false;
    }
    out->table = table;
    out->count = count;
    out->index = index;
    out->row = row;
    out->uidLo = hostLo;
    out->uidHi = hostHi;
    if (refusalOut) *refusalOut = 0;
    return true;
}

bool HostRaceValidateNativeRaceBagRoundTrip(unsigned bag, unsigned key, const char** refusalOut) {
    unsigned bagKey = 0u, nativeId = 0u, nativeName = 0u, nameLength = 0u;
    char name[kHostRaceStringCapacity];
    if (refusalOut) *refusalOut = "native_race_roundtrip_unresolved";
    if (!bag || bag > 0xFFFFFFFFu - 0x74u || !PageCovers(bag, 0x74u) ||
        !PageCovers(kHostRaceNativeRaceIdFromNameVa, sizeof(kHostRaceNativeRaceIdFromNameBytes)) ||
        !PageCovers(kHostRaceNativeRaceNameFromIdVa, sizeof(kHostRaceNativeRaceNameFromIdBytes))) {
        if (refusalOut) *refusalOut = "native_race_abi_unavailable";
        return false;
    }
    if (key == kHostRaceRaceInvalidId || key == kHostRaceUnsetUid ||
        !ReadU32(bag + 0x54u, &bagKey) || bagKey != key ||
        !HostRaceReadBoundedString(bag + 0x70u, name, sizeof(name), &nameLength)) {
        if (refusalOut) *refusalOut = "native_race_bag_key_or_name_invalid";
        return false;
    }
    nativeId = HostRaceCallNativeRaceIdFromName(bag + 0x70u);
    if (nativeId == kHostRaceRaceInvalidId || nativeId != key) {
        if (refusalOut) *refusalOut = "native_race_name_to_id_mismatch";
        return false;
    }
    nativeName = HostRaceCallNativeRaceNameFromId(key);
    if (nativeName != bag + 0x0Cu || !PageCovers(bag + 0x0Cu, 4u)) {
        if (refusalOut) *refusalOut = "native_race_id_to_name_mismatch";
        return false;
    }
    if (refusalOut) *refusalOut = 0;
    return true;
}

bool HostRaceResolveSelectedNativeRace(unsigned p, unsigned selectedRecord, unsigned sbp,
                                  unsigned* keyOut, unsigned* groupOut, unsigned* resolvedOut,
                                  unsigned* bagOut, const char** refusalOut) {
    if (!HostRaceDeriveUniqueResolverKey(p, selectedRecord, sbp, keyOut, groupOut,
                                    resolvedOut, bagOut, refusalOut)) return false;
    return HostRaceValidateNativeRaceBagRoundTrip(*bagOut, *keyOut, refusalOut);
}

void HostRaceRacePublishRefuse(const char* reason, unsigned frame, unsigned row, unsigned slot,
                          unsigned generation, unsigned uidLo, unsigned uidHi,
                          unsigned oldKey, unsigned key, unsigned groupIndex,
                          unsigned bag, unsigned selectedSbp, unsigned resolved) {
    ++g_hostRaceRacePublishRefused;
    if (g_hostRaceRacePublishRefusalLogs < 16u) {
        ++g_hostRaceRacePublishRefusalLogs;
        Log("HOST_RACE_RACE_PUBLISH_REFUSE reason=%s frame=0x%08X row=0x%08X slot=0x%08X "
            "generation=%u host_uid=%08X:%08X old_key=%u key=%u group=%u bag=0x%08X "
            "selected_sbp=0x%08X resolver=0x%08X",
            reason ? reason : "unknown", frame, row, slot, generation, uidLo, uidHi,
            oldKey, key, groupIndex, bag, selectedSbp, resolved);
    }
}

void HostRaceRacePublishDropValidation() {
    InterlockedCompareExchange(&g_hostRaceRacePublishState, 0, 1);
}

void HostRaceRacePublishBefore(unsigned frame, unsigned row, unsigned slot) {
    ++g_hostRaceRacePublishEntries;
    unsigned generation = 0u, uidLo = 0u, uidHi = 0u;
    unsigned p = 0u, s = 0u, sbp = 0u, key = 0u, group = 0u, resolved = 0u, bag = 0u;
    unsigned oldKey = 0u;
    HostRaceBuilderHostRowFacts facts = { 0u, 0u, 0u, 0u, 0u, 0u };
    LssSessionStateV1 session;
    const char* reason = 0;
    const char* selectionReason = 0;
    if (!ReadProductSessionSnapshot(&session, &reason)) {
        HostRaceRacePublishRefuse(reason ? reason : "session_snapshot_unavailable", frame, row,
                             slot, 0u, 0u, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu,
                             0u, 0u, 0u, 0u);
        return;
    }
    generation = session.generation;
    if (session.global_mode == LSS_MODE_AI)
        HostRaceRecordAiNativeTableCensus(kHostRaceAiCensusPublisher, frame, row,
                                     0xFFFFFFFFu, &session);
    if (!IsFrozenLocalHostRace(&session)) {
        if (session.start_kind != LSS_START_LOCAL || session.global_mode != LSS_MODE_SOLO)
            return;
        HostRaceRacePublishRefuse("session_not_frozen_local_solo", frame, row, slot, generation,
                             0u, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u, 0u, 0u);
        return;
    }
    if (InterlockedCompareExchange(&g_hostRaceRacePublishState, 1, 0) != 0) {
        HostRaceRacePublishRefuse("another_race_pair_active", frame, row, slot, generation,
                             0u, 0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u, 0u, 0u);
        return;
    }
    const bool twoHuman = IsFrozenTwoHumanOpenAi(&session);
    HostRaceTwoHumanOpenAiContext twoHumanCtx = {};
    unsigned targetHeroIndex = 0u;
    if (twoHuman) {
        if (!HostRaceReadTwoHumanOpenAiContext(&twoHumanCtx, &reason)) {
            HostRaceRacePublishRefuse(reason, frame, row, slot, generation, uidLo, uidHi,
                                 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u, 0u, 0u);
            HostRaceRacePublishDropValidation();
            return;
        }
        bool isHumanRow = false;
        if (!HostRaceReadTwoHumanBuilderRow(frame, row, twoHumanCtx, &facts,
                                       &isHumanRow, &targetHeroIndex, &reason)) {
            HostRaceRacePublishRefuse(reason, frame, row, slot, generation, uidLo, uidHi,
                                 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u, 0u, 0u);
            HostRaceRacePublishDropValidation();
            return;
        }
        if (!isHumanRow) {
            HostRaceRacePublishDropValidation();
            return;
        }
    } else if (!HostRaceReadUniqueBuilderHostRow(frame, row, &facts, &reason)) {
        HostRaceRacePublishRefuse(reason, frame, row, slot, generation, uidLo, uidHi,
                             0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u, 0u, 0u);
        HostRaceRacePublishDropValidation();
        return;
    }
    uidLo = facts.uidLo;
    uidHi = facts.uidHi;
    if (!slot || slot > 0xFFFFFFFFu - 0xA1u || !PageCovers(slot, 0xA1u)) {
        HostRaceRacePublishRefuse("current_gameinfo_slot_unreadable", frame, row, slot, generation,
                             uidLo, uidHi, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u, 0u, 0u);
        HostRaceRacePublishDropValidation();
        return;
    }
    const unsigned keyAddress = row + kHostRaceBuilderRaceKeyOffset;
    if (!ReadU32(keyAddress, &oldKey) || !PageWritable(keyAddress, 4u)) {
        HostRaceRacePublishRefuse("builder_race_field_unreadable_or_unwritable", frame, row, slot,
                             generation, uidLo, uidHi, 0xFFFFFFFFu, 0xFFFFFFFFu,
                             0u, 0u, 0u, 0u);
        HostRaceRacePublishDropValidation();
        return;
    }
    // Preserve the engine's intentional 0xFF default-race branch exactly.
    if (oldKey == kHostRaceRaceInvalidId) {
        ++g_hostRaceRacePublishNoop;
        if (g_hostRaceRacePublishNoop <= 8u)
            Log("HOST_RACE_RACE_PUBLISH_NOOP reason=native_default_preserved frame=0x%08X row=0x%08X "
                "generation=%u host_uid=%08X:%08X old_key=%u",
                frame, row, generation, uidLo, uidHi, oldKey);
        HostRaceRacePublishDropValidation();
        return;
    }
    const bool sbpOk = twoHuman
        ? HostRaceReadHeroRecordByIndex(targetHeroIndex, &p, &s, &sbp, &selectionReason)
        : HostRaceReadSelectedSbp(&p, &s, &sbp, &selectionReason);
    if (!sbpOk) {
        HostRaceRacePublishRefuse(selectionReason ? selectionReason : "selected_sbp_unavailable",
                             frame, row, slot, generation, uidLo, uidHi, oldKey,
                             0xFFFFFFFFu, 0u, 0u, 0u, 0u);
        HostRaceRacePublishDropValidation();
        return;
    }
    if (!HostRaceResolveSelectedNativeRace(p, s, sbp, &key, &group, &resolved, &bag, &reason)) {
        HostRaceRacePublishRefuse(reason ? reason : "selected_native_race_unresolved", frame, row,
                             slot, generation, uidLo, uidHi, oldKey, key, group, bag, sbp, resolved);
        HostRaceRacePublishDropValidation();
        return;
    }
    if (oldKey == key) {
        ++g_hostRaceRacePublishNoop;
        if (g_hostRaceRacePublishNoop <= 8u)
            Log("HOST_RACE_RACE_PUBLISH_NOOP reason=already_selected_key frame=0x%08X row=0x%08X "
                "generation=%u host_uid=%08X:%08X key=%u selected_sbp=0x%08X",
                frame, row, generation, uidLo, uidHi, key, sbp);
        HostRaceRacePublishDropValidation();
        return;
    }

    LssSessionStateV1 confirm;
    const char* confirmReason = 0;
    unsigned p2 = 0u, s2 = 0u, sbp2 = 0u;
    unsigned key2 = 0u, group2 = 0u, resolved2 = 0u, bag2 = 0u, oldKey2 = 0u;
    HostRaceBuilderHostRowFacts facts2 = { 0u, 0u, 0u, 0u, 0u, 0u };
    if (!ReadProductSessionSnapshot(&confirm, &confirmReason) || !IsFrozenLocalHostRace(&confirm) ||
        confirm.global_mode != session.global_mode || confirm.generation != generation ||
        (twoHuman && !IsFrozenTwoHumanOpenAi(&confirm))) {
        HostRaceRacePublishRefuse("session_generation_changed_before_store", frame, row, slot,
                             generation, uidLo, uidHi, oldKey, key, group, bag, sbp, resolved);
        HostRaceRacePublishDropValidation();
        return;
    }
    bool row2Ok = false;
    if (twoHuman) {
        HostRaceTwoHumanOpenAiContext twoHumanCtx2 = {};
        bool isHuman2 = false;
        unsigned targetHero2 = 0u;
        row2Ok = HostRaceReadTwoHumanOpenAiContext(&twoHumanCtx2, &reason) &&
            HostRaceReadTwoHumanBuilderRow(frame, row, twoHumanCtx2, &facts2, &isHuman2, &targetHero2, &reason) &&
            isHuman2 && targetHero2 == targetHeroIndex;
    } else {
        row2Ok = HostRaceReadUniqueBuilderHostRow(frame, row, &facts2, &reason);
    }
    if (!row2Ok ||
        facts2.uidLo != uidLo || facts2.uidHi != uidHi ||
        facts2.table != facts.table || facts2.count != facts.count || facts2.index != facts.index ||
        facts2.row != facts.row ||
        !ReadU32(keyAddress, &oldKey2) || oldKey2 != oldKey) {
        HostRaceRacePublishRefuse(reason ? reason : "host_row_or_race_field_changed_before_store",
                             frame, row, slot, generation, uidLo, uidHi, oldKey, key,
                             group, bag, sbp, resolved);
        HostRaceRacePublishDropValidation();
        return;
    }
    const bool sbp2Ok = twoHuman
        ? HostRaceReadHeroRecordByIndex(targetHeroIndex, &p2, &s2, &sbp2, &selectionReason)
        : HostRaceReadSelectedSbp(&p2, &s2, &sbp2, &selectionReason);
    if (!sbp2Ok ||
        p2 != p || s2 != s || sbp2 != sbp) {
        HostRaceRacePublishRefuse(selectionReason ? selectionReason : "selection_changed_before_store",
                             frame, row, slot, generation, uidLo, uidHi, oldKey, key,
                             group, bag, sbp, resolved);
        HostRaceRacePublishDropValidation();
        return;
    }
    if (!HostRaceResolveSelectedNativeRace(p2, s2, sbp2, &key2, &group2, &resolved2, &bag2, &reason) ||
        key2 != key || group2 != group || resolved2 != resolved || bag2 != bag) {
        HostRaceRacePublishRefuse(reason ? reason : "native_race_mapping_changed_before_store",
                             frame, row, slot, generation, uidLo, uidHi, oldKey, key,
                             group, bag, sbp, resolved);
        HostRaceRacePublishDropValidation();
        return;
    }
    if (!PageWritable(keyAddress, 4u)) {
        HostRaceRacePublishRefuse("builder_race_field_became_unwritable", frame, row, slot,
                             generation, uidLo, uidHi, oldKey, key, group, bag, sbp, resolved);
        HostRaceRacePublishDropValidation();
        return;
    }

    g_hostRaceRacePublishPair.frame = frame;
    g_hostRaceRacePublishPair.row = row;
    g_hostRaceRacePublishPair.slot = slot;
    g_hostRaceRacePublishPair.threadId = GetCurrentThreadId();
    g_hostRaceRacePublishPair.generation = generation;
    g_hostRaceRacePublishPair.uidLo = uidLo;
    g_hostRaceRacePublishPair.uidHi = uidHi;
    g_hostRaceRacePublishPair.oldKey = oldKey;
    g_hostRaceRacePublishPair.newKey = key;
    g_hostRaceRacePublishPair.selectionP = p;
    g_hostRaceRacePublishPair.selectedRecord = s;
    g_hostRaceRacePublishPair.selectedSbp = sbp;
    g_hostRaceRacePublishPair.groupIndex = group;
    g_hostRaceRacePublishPair.bag = bag;
    g_hostRaceRacePublishPair.resolved = resolved;
    g_hostRaceRacePublishPair.twoHumanOpenAi = twoHuman ? 1u : 0u;
    g_hostRaceRacePublishPair.targetHeroIndex = targetHeroIndex;
    *(unsigned*)(ULONG_PTR)keyAddress = key;
    if (*(const unsigned*)(ULONG_PTR)keyAddress != key) {
        unsigned afterFailure = 0u;
        bool restored = ReadU32(keyAddress, &afterFailure) && afterFailure == oldKey;
        if (!restored && afterFailure == key && PageWritable(keyAddress, 4u)) {
            *(unsigned*)(ULONG_PTR)keyAddress = oldKey;
            restored = ReadU32(keyAddress, &afterFailure) && afterFailure == oldKey;
        }
        HostRaceRacePublishRefuse(restored ? "builder_key_store_readback_failed_restored"
                                      : "builder_key_store_readback_restore_failed",
                             frame, row, slot, generation,
                             uidLo, uidHi, oldKey, key, group, bag, sbp, resolved);
        HostRaceRacePublishDropValidation();
        return;
    }
    InterlockedExchange(&g_hostRaceRacePublishState, 2);
    ++g_hostRaceRacePublishArmed;
    Log("HOST_RACE_RACE_PUBLISH_ARMED generation=%u host_uid=%08X:%08X frame=0x%08X row=0x%08X "
        "slot=0x%08X old_key=%u key=%u group=%u bag=0x%08X selected_sbp=0x%08X "
        "resolver=0x%08X restore=0x%08X",
        generation, uidLo, uidHi, frame, row, slot, oldKey, key, group, bag, sbp,
        resolved, kHostRaceRaceRestoreSiteVa);
}

void HostRaceRacePublishRestore(unsigned frame, unsigned row, unsigned slot) {
    if (InterlockedCompareExchange(&g_hostRaceRacePublishState, 0, 0) != 2) return;
    const HostRaceRacePublishPair pair = g_hostRaceRacePublishPair;
    if (GetCurrentThreadId() != pair.threadId || frame != pair.frame || row != pair.row) {
        HostRaceRacePublishRefuse("restore_pair_thread_frame_or_row_mismatch", frame, row, slot,
                             pair.generation, pair.uidLo, pair.uidHi, pair.oldKey,
                             pair.newKey, pair.groupIndex, pair.bag, pair.selectedSbp, pair.resolved);
        return;
    }
    unsigned currentGeneration = 0u, currentUidLo = 0u, currentUidHi = 0u;
    unsigned currentP = 0u, currentS = 0u, currentSbp = 0u;
    LssSessionStateV1 currentSession;
    const char* currentReason = 0;
    HostRaceBuilderHostRowFacts currentFacts = { 0u, 0u, 0u, 0u, 0u, 0u };
    bool contextMatches = ReadProductSessionSnapshot(&currentSession, &currentReason) &&
        IsFrozenLocalHostRace(&currentSession) && currentSession.generation == pair.generation;
    if (pair.twoHumanOpenAi) {
        HostRaceTwoHumanOpenAiContext ctxNow = {};
        bool isHumanNow = false;
        unsigned targetHeroNow = 0u;
        contextMatches = contextMatches && IsFrozenTwoHumanOpenAi(&currentSession) &&
            HostRaceReadTwoHumanOpenAiContext(&ctxNow, &currentReason) &&
            HostRaceReadTwoHumanBuilderRow(frame, row, ctxNow, &currentFacts,
                                      &isHumanNow, &targetHeroNow, &currentReason) &&
            isHumanNow && targetHeroNow == pair.targetHeroIndex &&
            currentFacts.uidLo == pair.uidLo && currentFacts.uidHi == pair.uidHi &&
            HostRaceReadHeroRecordByIndex(pair.targetHeroIndex, &currentP, &currentS,
                                     &currentSbp, &currentReason) &&
            currentP == pair.selectionP && currentS == pair.selectedRecord &&
            currentSbp == pair.selectedSbp;
    } else {
        contextMatches = contextMatches &&
            HostRaceReadUniqueBuilderHostRow(frame, row, &currentFacts, &currentReason) &&
            currentFacts.uidLo == pair.uidLo && currentFacts.uidHi == pair.uidHi &&
            HostRaceReadSelectedSbp(&currentP, &currentS, &currentSbp, &currentReason) &&
            currentP == pair.selectionP && currentS == pair.selectedRecord &&
            currentSbp == pair.selectedSbp;
    }
    currentUidLo = currentFacts.uidLo;
    currentUidHi = currentFacts.uidHi;
    currentGeneration = currentSession.generation;
    if (!contextMatches) {
        Log("HOST_RACE_RACE_PUBLISH_RESTORE_CONTEXT_CHANGED saved_generation=%u current_generation=%u "
            "saved_uid=%08X:%08X current_uid=%08X:%08X frame=0x%08X row=0x%08X "
            "slot=0x%08X reason=%s; restoring same-call row only",
            pair.generation, currentGeneration, pair.uidLo, pair.uidHi,
            currentUidLo, currentUidHi, frame, row, slot,
            currentReason ? currentReason : "selection_or_row_changed");
    }
    const unsigned keyAddress = row + kHostRaceBuilderRaceKeyOffset;
    unsigned current = 0u;
    if (!ReadU32(keyAddress, &current) || !PageWritable(keyAddress, 4u)) {
        HostRaceRacePublishRefuse("restore_row_race_field_unreadable_or_unwritable", frame, row, slot,
                             pair.generation, pair.uidLo, pair.uidHi, pair.oldKey,
                             pair.newKey, pair.groupIndex, pair.bag, pair.selectedSbp, pair.resolved);
        return;
    }
    if (current == pair.oldKey) {
        InterlockedExchange(&g_hostRaceRacePublishState, 0);
        ++g_hostRaceRacePublishRestored;
        Log("HOST_RACE_RACE_PUBLISH_RESTORED generation=%u host_uid=%08X:%08X frame=0x%08X "
            "row=0x%08X old_key=%u key=%u state=already_original",
            pair.generation, pair.uidLo, pair.uidHi, frame, row, pair.oldKey, pair.newKey);
        return;
    }
    if (current != pair.newKey) {
        HostRaceRacePublishRefuse("restore_value_no_longer_ours", frame, row, slot, pair.generation,
                             pair.uidLo, pair.uidHi, pair.oldKey, pair.newKey,
                             pair.groupIndex, pair.bag, pair.selectedSbp, pair.resolved);
        InterlockedExchange(&g_hostRaceRacePublishState, 0);
        return;
    }
    // This is the same per-call builder copy and exact thread/frame/row that was armed.
    // Cleanup remains safe even if session state changed after the two native consumers.
    *(unsigned*)(ULONG_PTR)keyAddress = pair.oldKey;
    if (*(const unsigned*)(ULONG_PTR)keyAddress != pair.oldKey) {
        HostRaceRacePublishRefuse("restore_readback_failed", frame, row, slot, pair.generation,
                             pair.uidLo, pair.uidHi, pair.oldKey, pair.newKey,
                             pair.groupIndex, pair.bag, pair.selectedSbp, pair.resolved);
        return;
    }
    InterlockedExchange(&g_hostRaceRacePublishState, 0);
    ++g_hostRaceRacePublishRestored;
    Log("HOST_RACE_RACE_PUBLISH_RESTORED generation=%u host_uid=%08X:%08X frame=0x%08X "
        "row=0x%08X slot=0x%08X old_key=%u key=%u slot_changed=%u context_matches=%u",
        pair.generation, pair.uidLo, pair.uidHi, frame, row, slot, pair.oldKey,
        pair.newKey, slot != pair.slot ? 1u : 0u, contextMatches ? 1u : 0u);
}

void HostRaceReaderRefuse(const char* reason, unsigned frame, unsigned row, unsigned status,
                     unsigned generation, unsigned uidLo, unsigned uidHi,
                     unsigned key, unsigned selectedSbp, unsigned resolved) {
    ++g_hostRaceReaderRefused;
    if (g_hostRaceReaderRefusalLogs < 16u) {
        ++g_hostRaceReaderRefusalLogs;
        Log("HOST_RACE_IDENTITY_REFUSE reason=%s frame=0x%08X row=0x%08X header_al=%u "
            "generation=%u host_uid=%08X:%08X key=%u selected_sbp=0x%08X resolver=0x%08X",
            reason ? reason : "unknown", frame, row, status & 0xFFu, generation,
            uidLo, uidHi, key, selectedSbp, resolved);
    }
}

extern "C" __declspec(dllexport) void __cdecl SlHostRaceRacePublishBeforeHandler(
    unsigned frame, unsigned row, unsigned slot) {
    HostRaceRacePublishBefore(frame, row, slot);
}

extern "C" __declspec(dllexport) void __cdecl SlHostRaceRacePublishRestoreHandler(
    unsigned frame, unsigned row, unsigned slot) {
    HostRaceRacePublishRestore(frame, row, slot);
}

extern "C" __declspec(dllexport) void __cdecl SlHostRaceReaderHandler(unsigned frame, unsigned row,
                                                                  unsigned headerStatus) {
    ++g_hostRaceReaderEntries;
    LssSessionStateV1 session;
    const char* sessionReason = 0;
    unsigned generation = 0u, uidLo = 0u, uidHi = 0u, selectedSbp = 0u, p = 0u, s = 0u;
    unsigned resolverKey = 0u, groupIndex = 0u, resolved = 0u;
    if ((headerStatus & 0xFFu) != 0u) {
        if (ReadProductSessionSnapshot(&session, &sessionReason) &&
            session.global_mode == LSS_MODE_AI)
            HostRaceRecordAiNativeTableCensus(kHostRaceAiCensusReader, frame, row,
                                         headerStatus, &session);
        HostRaceReaderRefuse("header_succeeded", frame, row, headerStatus, 0u, 0u, 0u, 0u, 0u, 0u);
        return;
    }
    if (!ReadProductSessionSnapshot(&session, &sessionReason)) {
        HostRaceReaderRefuse(sessionReason ? sessionReason : "session_snapshot_unavailable",
                        frame, row, headerStatus, 0u, 0u, 0u, 0u, 0u, 0u);
        return;
    }
    if (session.global_mode == LSS_MODE_AI)
        HostRaceRecordAiNativeTableCensus(kHostRaceAiCensusReader, frame, row,
                                     headerStatus, &session);
    if (!IsFrozenLocalHostRace(&session)) {
        HostRaceReaderRefuse("session_not_frozen_local_solo_or_ai",
                        frame, row, headerStatus, 0u, 0u, 0u, 0u, 0u, 0u);
        return;
    }
    generation = session.generation;
    if (!frame || frame < kHostRaceFrameTableBeginOffset || frame < kHostRaceFrameTableCountOffset ||
        frame < kHostRaceFrameContextOffset || !row ||
        frame > 0xFFFFFFFFu - kHostRaceArgOffset || !PageCovers(frame + kHostRaceArgOffset, 4u)) {
        HostRaceReaderRefuse("frame_unreadable", frame, row, headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
        return;
    }
    unsigned arg = 0u, table = 0u, count = 0u;
    if (!ReadU32(frame + kHostRaceArgOffset, &arg) ||
        !ReadU32(frame - kHostRaceFrameTableBeginOffset, &table) || !table ||
        !ReadU32(frame - kHostRaceFrameTableCountOffset, &count) ||
        count == 0u || count > kHostRaceMaxRows || count > 0xFFFFFFFFu / kRowStride) {
        HostRaceReaderRefuse("dispatcher_table_shape", frame, row, headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
        return;
    }
    const unsigned span = count * kRowStride;
    if (table > 0xFFFFFFFFu - span || !PageCovers(table, span)) {
        HostRaceReaderRefuse("table_unreadable", frame, row, headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
        return;
    }
    if (row < table || row >= table + span || ((row - table) % kRowStride) != 0u ||
        !PageCovers(row, kHostRaceRowBufferOffset + 0x0Cu)) {
        HostRaceReaderRefuse("row_not_in_current_table", frame, row, headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
        return;
    }
    const bool twoHuman = IsFrozenTwoHumanOpenAi(&session);
    HostRaceTwoHumanOpenAiContext twoHumanCtx = {};
    unsigned targetHeroIndex = 0u;
    const char* twoHumanReason = 0;
    if (twoHuman) {
        unsigned loopIndex = 0u, loopCount = 0u;
        if (frame < kHostRaceReaderFrameLoopCountOffset ||
            !ReadU32(frame - kHostRaceReaderFrameLoopCountOffset, &loopCount) ||
            !ReadU32(frame - kHostRaceReaderFrameLoopIndexOffset, &loopIndex) ||
            loopCount != count || loopIndex >= count ||
            table + loopIndex * kRowStride != row ||
            (arg != kHostRaceRequiredArg && !(loopIndex > 0u && arg == kHostRaceReaderPostLoopArg))) {
            HostRaceReaderRefuse("dispatcher_table_shape", frame, row, headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
            return;
        }
        bool isHumanRow = false;
        if (!HostRaceReadTwoHumanOpenAiContext(&twoHumanCtx, &twoHumanReason) ||
            !HostRaceReadTwoHumanTableHero(
                table, count, kRowStride, kRowKindOffset, kRowUidLoOffset, kRowUidHiOffset,
                row, twoHumanCtx, &isHumanRow, &targetHeroIndex, &uidLo, &uidHi, &twoHumanReason)) {
            HostRaceReaderRefuse(twoHumanReason ? twoHumanReason : "two_human_row_unreadable",
                            frame, row, headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
            return;
        }
        if (!isHumanRow) {
            HostRaceReaderRefuse("current_ai_row_not_human", frame, row, headerStatus, generation,
                            0u, 0u, 0u, 0u, 0u);
            return;
        }
    } else {
        if (arg != kHostRaceRequiredArg) {
            HostRaceReaderRefuse("dispatcher_table_shape", frame, row, headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
            return;
        }
        if (!HostRaceReadUniqueSoloHostUid(table, count, &uidLo, &uidHi)) {
            HostRaceReaderRefuse("host_playeruid_not_unique_or_unreadable", frame, row,
                            headerStatus, generation, 0u, 0u, 0u, 0u, 0u);
            return;
        }
        unsigned currentKind = 0u;
        if (session.global_mode == LSS_MODE_AI &&
            (!ReadU32(row + kRowKindOffset, &currentKind) || currentKind != kHostRaceBuilderHumanKind)) {
            HostRaceReaderRefuse("current_ai_row_not_human", frame, row, headerStatus, generation,
                            uidLo, uidHi, 0u, 0u, 0u);
            return;
        }
        unsigned matchingRows = 0u;
        for (unsigned i = 0u; i < count; ++i) {
            const unsigned candidate = table + i * kRowStride;
            unsigned lo = 0u, hi = 0u;
            if (!ReadU32(candidate + kRowUidLoOffset, &lo) ||
                !ReadU32(candidate + kRowUidHiOffset, &hi)) {
                HostRaceReaderRefuse("row_uid_unreadable", frame, row, headerStatus, generation,
                                uidLo, uidHi, 0u, 0u, 0u);
                return;
            }
            if (lo == uidLo && hi == uidHi) {
                ++matchingRows;
                if (candidate != row) {
                    HostRaceReaderRefuse("current_row_not_host", frame, row, headerStatus, generation,
                                    uidLo, uidHi, 0u, 0u, 0u);
                    return;
                }
            }
        }
        if (matchingRows != 1u) {
            HostRaceReaderRefuse("host_row_not_unique", frame, row, headerStatus, generation,
                            uidLo, uidHi, 0u, 0u, 0u);
            return;
        }
    }
    const char* selectionReason = 0;
    const bool sbpOk = twoHuman
        ? HostRaceReadHeroRecordByIndex(targetHeroIndex, &p, &s, &selectedSbp, &selectionReason)
        : HostRaceReadSelectedSbp(&p, &s, &selectedSbp, &selectionReason);
    if (!sbpOk) {
        HostRaceReaderRefuse(selectionReason ? selectionReason : "selected_sbp_unavailable", frame, row, headerStatus,
                        generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }
    const char* resolverRefusal = 0;
    if (!HostRaceDeriveUniqueResolverKey(p, s, selectedSbp, &resolverKey, &groupIndex,
                                    &resolved, 0, &resolverRefusal)) {
        HostRaceReaderRefuse(resolverRefusal, frame, row, headerStatus,
                        generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }

    const unsigned context = frame - kHostRaceFrameContextOffset;
    unsigned contextBuffer = 0u, cursor = 0u, backing = 0u, capacity = 0u, length = 0u;
    unsigned char prefix[sizeof(kHostRaceReaderPrefix)];
    if (!PageCovers(context, kHostRaceContextCursorOffset + 4u) ||
        !ReadU32(context + kHostRaceContextBufferOffset, &contextBuffer) ||
        contextBuffer != row + kHostRaceRowBufferOffset ||
        !ReadU32(context + kHostRaceContextCursorOffset, &cursor) || cursor != kHostRaceReaderOldCursor ||
        !ReadU32(contextBuffer + kHostRaceReaderObjectBackingOffset, &backing) || !backing ||
        !ReadU32(contextBuffer + kHostRaceReaderObjectCapacityOffset, &capacity) ||
        !ReadU32(contextBuffer + kHostRaceReaderObjectLengthOffset, &length) ||
        length != kHostRaceReaderLength || capacity < length || !PageCovers(backing, length)) {
        HostRaceReaderRefuse("reader_object_or_cursor_shape", frame, row, headerStatus,
                        generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }
    for (unsigned i = 0u; i < sizeof(kHostRaceReaderPrefix); ++i) {
        if (!ReadU8(backing + i, &prefix[i]) || prefix[i] != kHostRaceReaderPrefix[i]) {
            HostRaceReaderRefuse("reader_prefix_mismatch", frame, row, headerStatus,
                            generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
            return;
        }
    }
    const unsigned keyAddress = row + kRowRaceIdOffset;
    const unsigned cursorAddress = context + kHostRaceContextCursorOffset;
    unsigned oldKey = 0u, oldCursor = 0u;
    if (!ReadU32(keyAddress, &oldKey) || !ReadU32(cursorAddress, &oldCursor) ||
        oldCursor != kHostRaceReaderOldCursor || !PageWritable(keyAddress, 4u) ||
        !PageWritable(cursorAddress, 4u)) {
        HostRaceReaderRefuse("paired_write_targets_not_writable", frame, row, headerStatus,
                        generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }
    LssSessionStateV1 confirm;
    const char* confirmReason = 0;
    unsigned p2 = 0u, s2 = 0u, sbp2 = 0u, uidLo2 = 0u, uidHi2 = 0u;
    unsigned table2 = 0u, count2 = 0u, rowLo2 = 0u, rowHi2 = 0u;
    if (!ReadProductSessionSnapshot(&confirm, &confirmReason) || !IsFrozenLocalHostRace(&confirm) ||
        confirm.global_mode != session.global_mode || confirm.generation != generation ||
        (twoHuman && !IsFrozenTwoHumanOpenAi(&confirm))) {
        HostRaceReaderRefuse("selection_session_or_host_changed_before_write", frame, row,
                        headerStatus, generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }
    selectionReason = 0;
    const bool sbp2Ok = twoHuman
        ? HostRaceReadHeroRecordByIndex(targetHeroIndex, &p2, &s2, &sbp2, &selectionReason)
        : HostRaceReadSelectedSbp(&p2, &s2, &sbp2, &selectionReason);
    if (!sbp2Ok) {
        HostRaceReaderRefuse(selectionReason ? selectionReason : "selected_sbp_unavailable", frame, row,
                        headerStatus, generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }
    bool rowStillMatches = ReadU32(frame - kHostRaceFrameTableBeginOffset, &table2) && table2 == table &&
        ReadU32(frame - kHostRaceFrameTableCountOffset, &count2) && count2 == count &&
        ReadU32(row + kRowUidLoOffset, &rowLo2) && ReadU32(row + kRowUidHiOffset, &rowHi2) &&
        rowLo2 == uidLo && rowHi2 == uidHi;
    if (rowStillMatches) {
        if (twoHuman) {
            HostRaceTwoHumanOpenAiContext ctx2 = {};
            bool isHuman2 = false;
            unsigned hero2 = 0u;
            const char* r2 = 0;
            rowStillMatches = HostRaceReadTwoHumanOpenAiContext(&ctx2, &r2) &&
                HostRaceReadTwoHumanTableHero(table2, count2, kRowStride,
                                         kRowKindOffset, kRowUidLoOffset, kRowUidHiOffset,
                                         row, ctx2, &isHuman2, &hero2, &uidLo2, &uidHi2, &r2) &&
                isHuman2 && hero2 == targetHeroIndex && uidLo2 == uidLo && uidHi2 == uidHi;
        } else {
            unsigned currentKind2 = 0u;
            rowStillMatches = HostRaceReadUniqueSoloHostUid(table2, count2, &uidLo2, &uidHi2) &&
                (session.global_mode != LSS_MODE_AI ||
                 (ReadU32(row + kRowKindOffset, &currentKind2) &&
                  currentKind2 == kHostRaceBuilderHumanKind)) &&
                uidLo2 == uidLo && uidHi2 == uidHi;
        }
    }
    if (!rowStillMatches) {
        HostRaceReaderRefuse("host_row_changed_before_write", frame, row, headerStatus,
                        generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }
    if (p2 != p || s2 != s || sbp2 != selectedSbp ||
        uidLo2 != uidLo || uidHi2 != uidHi) {
        HostRaceReaderRefuse("selection_session_or_host_changed_before_write", frame, row,
                        headerStatus, generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }

    *(unsigned*)(ULONG_PTR)keyAddress = resolverKey;
    *(unsigned*)(ULONG_PTR)cursorAddress = kHostRaceReaderNewCursor;
    if (*(const unsigned*)(ULONG_PTR)keyAddress != resolverKey ||
        *(const unsigned*)(ULONG_PTR)cursorAddress != kHostRaceReaderNewCursor) {
        if (*(const unsigned*)(ULONG_PTR)keyAddress == resolverKey)
            *(unsigned*)(ULONG_PTR)keyAddress = oldKey;
        if (*(const unsigned*)(ULONG_PTR)cursorAddress == kHostRaceReaderNewCursor)
            *(unsigned*)(ULONG_PTR)cursorAddress = oldCursor;
        HostRaceReaderRefuse("paired_write_readback_failed_restored", frame, row, headerStatus,
                        generation, uidLo, uidHi, resolverKey, selectedSbp, resolved);
        return;
    }
    ++g_hostRaceReaderApplied;
    Log("HOST_RACE_IDENTITY_APPLIED generation=%u host_uid=%08X:%08X row=0x%08X old_key=%u key=%u "
        "group_index=%u selected_sbp=0x%08X resolver=0x%08X buffer=0x%08X cursor=4->8",
        generation, uidLo, uidHi, row, oldKey, resolverKey, groupIndex,
        selectedSbp, resolved, contextBuffer);
}

unsigned BuildHostRaceReaderStub(unsigned char* out, unsigned stubVa, unsigned handlerVa) {
    unsigned n = 0u;
    out[n++] = 0x9C; out[n++] = 0x60;                         // pushfd / pushad
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x1C; // saved EAX = header AL
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x08; // saved ESI = row
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x10; // saved EBP = frame
    out[n++] = 0xB8; *(unsigned*)(out + n) = handlerVa; n += 4u;
    out[n++] = 0xFF; out[n++] = 0xD0;                         // call handler(frame,row,status)
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x0C;       // add esp,12
    out[n++] = 0x61; out[n++] = 0x9D;                         // popad / popfd
    out[n++] = 0x8B; out[n++] = 0xC3;                         // replay mov eax,ebx
    out[n++] = 0x8D; out[n++] = 0x7D; out[n++] = 0xAC;       // replay lea edi,[ebp-54]
    out[n++] = 0xE9;
    *(int*)(out + n) = (int)(kHostRaceReaderResumeVa - (stubVa + n + 4u)); n += 4u;
    return n;
}

bool HostRaceReaderStubConsistent(const unsigned char* stub, unsigned stubVa,
                             unsigned len, unsigned handlerVa) {
    if (!stub || len != kHostRaceReaderStubLength) return false;
    const unsigned char prefix[] = {
        0x9C,0x60, 0xFF,0x74,0x24,0x1C, 0xFF,0x74,0x24,0x08,
        0xFF,0x74,0x24,0x10, 0xB8
    };
    for (unsigned i = 0u; i < sizeof(prefix); ++i) if (stub[i] != prefix[i]) return false;
    unsigned embedded = 0u;
    for (unsigned i = 0u; i < 4u; ++i) embedded |= (unsigned)stub[15u + i] << (8u * i);
    if (embedded != handlerVa || stub[19] != 0xFF || stub[20] != 0xD0 ||
        stub[21] != 0x83 || stub[22] != 0xC4 || stub[23] != 0x0C ||
        stub[24] != 0x61 || stub[25] != 0x9D || stub[26] != 0x8B ||
        stub[27] != 0xC3 || stub[28] != 0x8D || stub[29] != 0x7D ||
        stub[30] != 0xAC || stub[31] != 0xE9) return false;
    return Rel32LandsOn(stub, 32u, stubVa, kHostRaceReaderResumeVa);
}

unsigned BuildHostRaceRacePublishStub(unsigned char* out, unsigned stubVa, unsigned handlerVa,
                                 unsigned resumeVa, const unsigned char* replay, unsigned replayLen) {
    if (!out || !handlerVa || !resumeVa || !replay || replayLen != 7u) return 0u;
    unsigned n = 0u;
    out[n++] = 0x9C; out[n++] = 0x60;                         // pushfd / pushad
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x04; // saved ESI = slot
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x14; // saved EBX = row
    out[n++] = 0xFF; out[n++] = 0x74; out[n++] = 0x24; out[n++] = 0x10; // saved EBP = frame
    out[n++] = 0xB8; *(unsigned*)(out + n) = handlerVa; n += 4u;
    out[n++] = 0xFF; out[n++] = 0xD0;                         // call handler(frame,row,slot)
    out[n++] = 0x83; out[n++] = 0xC4; out[n++] = 0x0C;       // cdecl cleanup
    out[n++] = 0x61; out[n++] = 0x9D;                         // popad / popfd
    for (unsigned i = 0u; i < replayLen; ++i) out[n++] = replay[i];
    out[n++] = 0xE9;
    *(int*)(out + n) = (int)(resumeVa - (stubVa + n + 4u)); n += 4u;
    return n;
}

bool HostRaceRacePublishStubConsistent(const unsigned char* stub, unsigned stubVa, unsigned len,
                                  unsigned handlerVa, const unsigned char* replay,
                                  unsigned resumeVa) {
    if (!stub || !replay || len != kHostRaceRacePublishStubLength) return false;
    const unsigned char prefix[] = {
        0x9C,0x60, 0xFF,0x74,0x24,0x04, 0xFF,0x74,0x24,0x14,
        0xFF,0x74,0x24,0x10, 0xB8
    };
    for (unsigned i = 0u; i < sizeof(prefix); ++i) if (stub[i] != prefix[i]) return false;
    unsigned embedded = 0u;
    for (unsigned i = 0u; i < 4u; ++i) embedded |= (unsigned)stub[15u + i] << (8u * i);
    if (embedded != handlerVa || stub[19] != 0xFF || stub[20] != 0xD0 ||
        stub[21] != 0x83 || stub[22] != 0xC4 || stub[23] != 0x0C ||
        stub[24] != 0x61 || stub[25] != 0x9D) return false;
    for (unsigned i = 0u; i < 7u; ++i) if (stub[26u + i] != replay[i]) return false;
    if (stub[kHostRaceRacePublishStubOffJmp] != 0xE9) return false;
    if (kHostRaceRacePublishStubOffJmpField + kStubRelFieldSize != len) return false;
    return Rel32LandsOn(stub, kHostRaceRacePublishStubOffJmpField, stubVa, resumeVa);
}

void HostRaceRaceRollbackFailedInstall(unsigned char* stub, unsigned char* mstub,
                                  unsigned char* vstub, unsigned char* hostRacestub,
                                  unsigned char* beforeStub, unsigned char* restoreStub,
                                  bool beforeAttempted, bool restoreAttempted) {
#if defined(LSS_UNIFIED_RUNTIME)
    // Any site may already be executing a stub. Keep all pages and their owner
    // reachable; a later Stop reports failure rather than pretending to drain.
    g_stub = stub; g_matyStub = mstub; g_soloValidateStub = vstub;
    g_hostRaceReaderStub = hostRacestub; g_hostRaceRaceBeforeStub = beforeStub;
    g_hostRaceRaceRestoreStub = restoreStub;
    (void)beforeAttempted; (void)restoreAttempted;
#else
    if (restoreAttempted)
        WriteCode((void*)kHostRaceRaceRestoreSiteVa, g_hostRaceRaceRestoreSaved,
                  kHostRaceRaceRestoreSiteSteal);
    if (beforeAttempted)
        WriteCode((void*)kHostRaceRaceBeforeSiteVa, g_hostRaceRaceBeforeSaved,
                  kHostRaceRaceBeforeSiteSteal);
    WriteCode((void*)kHostRaceReaderSiteVa, g_hostRaceReaderSaved, kHostRaceReaderSiteSteal);
    WriteCode((void*)kSoloValidateSiteVa, g_soloValidateSaved, kSoloValidateSiteSteal);
    WriteCode((void*)kMatySiteVa, g_matySaved, kMatySiteSteal);
    WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
    if (stub) VirtualFree(stub, 0, MEM_RELEASE);
    if (mstub) VirtualFree(mstub, 0, MEM_RELEASE);
    if (vstub) VirtualFree(vstub, 0, MEM_RELEASE);
    if (hostRacestub) VirtualFree(hostRacestub, 0, MEM_RELEASE);
    if (beforeStub) VirtualFree(beforeStub, 0, MEM_RELEASE);
    if (restoreStub) VirtualFree(restoreStub, 0, MEM_RELEASE);
#endif
}

// ===========================================================================
// 9. install / uninstall (fail closed, one site, rollback)
// ===========================================================================
void Uninstall();

bool Install() {
    unsigned char* hostRaceRaceBeforeStub = 0;
    unsigned char* hostRaceRaceRestoreStub = 0;
    LoadProductSessionConfig();
    LogInit();
    Log("PRODUCT_SESSION required=%u src=%s", g_productSessionRequired,
        g_productSessionSource ? g_productSessionSource : "unknown");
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
        // Print exactly what this process holds, so "something rewrote the bytes at
        // runtime" cannot be confused with "the module read the wrong address".
        char got[kSiteSteal * 3 + 1], r1[sizeof(kReplay1Bytes) * 3 + 1], r2[sizeof(kReplay2Bytes) * 3 + 1];
        char win[17 * 3 + 1];
        HexLine(kSiteVa, kSiteSteal, got, sizeof(got));
        HexLine(kReplay1Va, sizeof(kReplay1Bytes), r1, sizeof(r1));
        HexLine(kReplay2Va, sizeof(kReplay2Bytes), r2, sizeof(r2));
        HexLine(kSiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("ABORT site bytes differ: base=0x%08X site=0x%08X read=[%s] want=[8B FE 89 75 EC]",
            g_seenBase, kSiteVa, got);
        Log("ABORT site detail: mov edi,esi@0x%08X read=[%s] want=[8B FE] "
            "mov [ebp-0x14],esi@0x%08X read=[%s] want=[89 75 EC]",
            kReplay1Va, r1, kReplay2Va, r2);
        Log("ABORT page detail: 16 bytes at 0x%08X = [%s]", kSiteVa & ~0x0Fu, win);
        return false;
    }
    if (!ResumeIntact()) {
        ++g_refusals;
        char got[sizeof(kResumeBytes) * 3 + 1];
        HexLine(kResumeVa, sizeof(kResumeBytes), got, sizeof(got));
        Log("ABORT resume changed: 0x%08X read=[%s] want=[E8 44 46 FD FF] (call 0x0041A84D)",
            kResumeVa, got);
        return false;
    }
    unsigned badAnchor = 0;
    if (!AnchorsIntact(&badAnchor)) {
        ++g_refusals;
        char got[16 * 3 + 1];
        HexLine(badAnchor, 6u, got, sizeof(got));
        Log("ABORT anchor changed at 0x%08X: read=[%s] - the population path this module "
            "depends on is not the analysed one", badAnchor, got);
        return false;
    }

    // ---- THE SECOND SITE. Install succeeds only when BOTH sites verify: every one of
    // ---- these checks runs BEFORE the first byte is patched, and each refusal names the
    // ---- site it belongs to, so a partial install is impossible by construction.
    if (!MatySiteBytesMatch()) {
        ++g_refusals;
        char got[kMatySiteSteal * 3 + 1], win[17 * 3 + 1];
        HexLine(kMatySiteVa, kMatySiteSteal, got, sizeof(got));
        HexLine(kMatySiteVa & ~0x0Fu, 16u, win, sizeof(win));
        Log("ABORT site bytes differ: site=0x%08X read=[%s] want=[E8 68 FF FB FF] "
            "(call 0x0041B9DC)", kMatySiteVa, got);
        Log("ABORT page detail: 16 bytes at 0x%08X = [%s]", kMatySiteVa & ~0x0Fu, win);
        return false;
    }
    if (!MatyResumeIntact()) {
        ++g_refusals;
        char got[sizeof(kMatyResumeBytes) * 3 + 1];
        HexLine(kMatyResumeVa, sizeof(kMatyResumeBytes), got, sizeof(got));
        Log("ABORT resume changed: site=0x%08X resume=0x%08X read=[%s] want=[84 C0 75 14] "
            "(test al,al / jne)", kMatySiteVa, kMatyResumeVa, got);
        return false;
    }
    if (!MatyAnchorsIntact(&badAnchor)) {
        ++g_refusals;
        char got[16 * 3 + 1];
        HexLine(badAnchor, 6u, got, sizeof(got));
        Log("ABORT anchor changed at 0x%08X (site=0x%08X): read=[%s] - the GameInfo "
            "provenance, the option vector or the mod validator is not the analysed one",
            badAnchor, kMatySiteVa, got);
        return false;
    }
    if (!SoloValidateSiteBytesMatch()) {
        ++g_refusals;
        char got[kSoloValidateSiteSteal * 3 + 1];
        HexLine(kSoloValidateSiteVa, kSoloValidateSiteSteal, got, sizeof(got));
        Log("ABORT SOLO minimum site bytes differ: site=0x%08X read=[%s]",
            kSoloValidateSiteVa, got);
        return false;
    }
    unsigned soloBadAnchor = 0u;
    if (!SoloValidateAnchorsIntact(&soloBadAnchor)) {
        ++g_refusals;
        char got[16 * 3 + 1];
        HexLine(soloBadAnchor, 8u, got, sizeof(got));
        Log("ABORT SOLO minimum anchor changed at 0x%08X read=[%s]",
            soloBadAnchor, got);
        return false;
    }
    if (!HostRaceReaderSiteBytesMatch()) {
        ++g_refusals;
        char got[kHostRaceReaderSiteSteal * 3 + 1];
        HexLine(kHostRaceReaderSiteVa, kHostRaceReaderSiteSteal, got, sizeof(got));
        Log("ABORT HostRace reader site differs at 0x%08X read=[%s]", kHostRaceReaderSiteVa, got);
        return false;
    }
    if (!HostRaceReaderResumeIntact()) {
        ++g_refusals;
        char got[sizeof(kHostRaceReaderResumeBytes) * 3 + 1];
        HexLine(kHostRaceReaderResumeVa, sizeof(kHostRaceReaderResumeBytes), got, sizeof(got));
        Log("ABORT HostRace reader resume differs at 0x%08X read=[%s]", kHostRaceReaderResumeVa, got);
        return false;
    }
    unsigned hostRaceBadAnchor = 0u;
    if (!HostRaceReaderAnchorsIntact(&hostRaceBadAnchor)) {
        ++g_refusals;
        char got[16 * 3 + 1];
        HexLine(hostRaceBadAnchor, 8u, got, sizeof(got));
        Log("ABORT HostRace reader anchor differs at 0x%08X read=[%s]", hostRaceBadAnchor, got);
        return false;
    }
    if (!HostRaceRaceBeforeSiteBytesMatch()) {
        ++g_refusals;
        char got[sizeof(kHostRaceRaceBeforeSiteBytes) * 3 + 1];
        HexLine(kHostRaceRaceBeforeSiteVa, sizeof(kHostRaceRaceBeforeSiteBytes), got, sizeof(got));
        Log("ABORT HostRace race pre-store site differs at 0x%08X read=[%s]",
            kHostRaceRaceBeforeSiteVa, got);
        return false;
    }
    if (!HostRaceRaceRestoreSiteBytesMatch()) {
        ++g_refusals;
        char got[sizeof(kHostRaceRaceRestoreSiteBytes) * 3 + 1];
        HexLine(kHostRaceRaceRestoreSiteVa, sizeof(kHostRaceRaceRestoreSiteBytes), got, sizeof(got));
        Log("ABORT HostRace race restore site differs at 0x%08X read=[%s]",
            kHostRaceRaceRestoreSiteVa, got);
        return false;
    }
    unsigned hostRaceRaceBadAnchor = 0u;
    if (!HostRaceRacePublishAnchorsIntact(&hostRaceRaceBadAnchor)) {
        ++g_refusals;
        char got[16 * 3 + 1];
        HexLine(hostRaceRaceBadAnchor, 12u, got, sizeof(got));
        Log("ABORT HostRace native race publication anchor differs at 0x%08X read=[%s]",
            hostRaceRaceBadAnchor, got);
        return false;
    }
    for (unsigned i = 0; i < kSiteSteal; ++i) g_saved[i] = g_site[i];
    for (unsigned i = 0; i < kMatySiteSteal; ++i) g_matySaved[i] = g_matySite[i];
    for (unsigned i = 0; i < kSoloValidateSiteSteal; ++i)
        g_soloValidateSaved[i] = g_soloValidateSite[i];
    for (unsigned i = 0; i < kHostRaceReaderSiteSteal; ++i) g_hostRaceReaderSaved[i] = g_hostRaceReaderSite[i];
    for (unsigned i = 0; i < kHostRaceRaceBeforeSiteSteal; ++i)
        g_hostRaceRaceBeforeSaved[i] = g_hostRaceRaceBeforeSite[i];
    for (unsigned i = 0; i < kHostRaceRaceRestoreSiteSteal; ++i)
        g_hostRaceRaceRestoreSaved[i] = g_hostRaceRaceRestoreSite[i];

    unsigned char* stub = (unsigned char*)AllocNear(kSiteVa, 0x100);
    if (!stub) { ++g_refusals; Log("ABORT could not allocate a stub near the site"); return false; }
    unsigned stubVa = (unsigned)(ULONG_PTR)stub;
    unsigned len = BuildStub(stub, stubVa);
    if (!StubFieldsConsistent(stub, stubVa, len)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT stub rel32 field does not resolve (stub=0x%08X site=0x%08X len=%u)",
            stubVa, kSiteVa, len);
        return false;
    }

    // ---- the second stub, near ITS site, and verified the same way before anything is
    // ---- patched. A failure here leaves the process untouched.
    unsigned char* mstub = (unsigned char*)AllocNear(kMatySiteVa, 0x100);
    if (!mstub) {
        VirtualFree(stub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT could not allocate a stub near the second site 0x%08X", kMatySiteVa);
        return false;
    }
    unsigned mstubVa = (unsigned)(ULONG_PTR)mstub;
    unsigned mlen = BuildMatyStub(mstub, mstubVa);
    if (!MatyStubFieldsConsistent(mstub, mstubVa, mlen)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT stub rel32 field does not resolve (stub=0x%08X site=0x%08X len=%u) - the "
            "replayed validator call or the resume moved", mstubVa, kMatySiteVa, mlen);
        return false;
    }

    unsigned char* vstub = (unsigned char*)AllocNear(kSoloValidateSiteVa, 0x100);
    if (!vstub) {
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT could not allocate a stub near SOLO minimum site 0x%08X", kSoloValidateSiteVa);
        return false;
    }
    unsigned vstubVa = (unsigned)(ULONG_PTR)vstub;
    unsigned vlen = BuildSoloValidateStub(vstub, vstubVa);
    if (!SoloValidateStubIsConsistent(vstub, vstubVa, vlen)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT SOLO minimum stub rel32/layout check failed stub=0x%08X len=%u",
            vstubVa, vlen);
        return false;
    }

    unsigned char* hostRacestub = (unsigned char*)AllocNear(kHostRaceReaderSiteVa, 0x100);
    if (!hostRacestub) {
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT could not allocate HostRace reader stub near 0x%08X", kHostRaceReaderSiteVa);
        return false;
    }
    unsigned hostRacestubVa = (unsigned)(ULONG_PTR)hostRacestub;
    unsigned hostRacelen = BuildHostRaceReaderStub(hostRacestub, hostRacestubVa,
                                         (unsigned)(ULONG_PTR)&SlHostRaceReaderHandler);
    if (!HostRaceReaderStubConsistent(hostRacestub, hostRacestubVa, hostRacelen,
                                 (unsigned)(ULONG_PTR)&SlHostRaceReaderHandler)) {
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        VirtualFree(hostRacestub, 0, MEM_RELEASE);
        ++g_refusals;
        Log("ABORT HostRace reader stub layout/rel32 failed stub=0x%08X len=%u", hostRacestubVa, hostRacelen);
        return false;
    }

    // `jmp stub` over the whole five-byte window: the window is exactly one `E9 rel32`,
    // so no padding byte is needed and none is written.
    unsigned char patch[kSiteSteal];
    patch[0] = 0xE9;
    *(int*)(patch + 1) = (int)((unsigned)(ULONG_PTR)stub - (kSiteVa + 5));
#if defined(LSS_UNIFIED_RUNTIME)
    // The writer can fail after modifying bytes; retain every candidate before
    // the first attempt, even when its readback or a later site fails.
    g_stub = stub; g_matyStub = mstub; g_soloValidateStub = vstub;
    g_hostRaceReaderStub = hostRacestub;
    g_runtimeSiteAttempted = true;
#endif
    if (!WriteCode((void*)kSiteVa, patch, kSiteSteal)) {
#if !defined(LSS_UNIFIED_RUNTIME)
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
        ++g_refusals;
        Log("ABORT could not patch the site");
        return false;
    }

    unsigned char back[kSiteSteal];
    for (unsigned i = 0; i < kSiteSteal; ++i) back[i] = g_site[i];
    for (unsigned i = 0; i < kSiteSteal; ++i) {
        if (back[i] != patch[i]) {
#if !defined(LSS_UNIFIED_RUNTIME)
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
            VirtualFree(stub, 0, MEM_RELEASE);
            VirtualFree(mstub, 0, MEM_RELEASE);
            VirtualFree(vstub, 0, MEM_RELEASE);
            VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
            ++g_refusals;
            Log("ABORT read-back verification failed site=0x%08X (install incomplete)", kSiteVa);
            return false;
        }
    }

    unsigned char mpatch[kMatySiteSteal];
    mpatch[0] = 0xE9;
    *(int*)(mpatch + 1) = (int)((unsigned)(ULONG_PTR)mstub - (kMatySiteVa + 5));
    if (!WriteCode((void*)kMatySiteVa, mpatch, kMatySiteSteal)) {
#if !defined(LSS_UNIFIED_RUNTIME)
        WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
        ++g_refusals;
        Log("ABORT could not patch the second site 0x%08X (install incomplete)",
            kMatySiteVa);
        return false;
    }

    unsigned char mback[kMatySiteSteal];
    for (unsigned i = 0; i < kMatySiteSteal; ++i) mback[i] = g_matySite[i];
    for (unsigned i = 0; i < kMatySiteSteal; ++i) {
        if (mback[i] != mpatch[i]) {
#if !defined(LSS_UNIFIED_RUNTIME)
            WriteCode((void*)kMatySiteVa, g_matySaved, kMatySiteSteal);
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
            VirtualFree(stub, 0, MEM_RELEASE);
            VirtualFree(mstub, 0, MEM_RELEASE);
            VirtualFree(vstub, 0, MEM_RELEASE);
            VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
            ++g_refusals;
            Log("ABORT read-back verification failed site=0x%08X (install incomplete)",
                kMatySiteVa);
            return false;
        }
    }

    unsigned char vpatch[kSoloValidateSiteSteal];
    vpatch[0] = 0xE9;
    *(int*)(vpatch + 1) = (int)((unsigned)(ULONG_PTR)vstub - (kSoloValidateSiteVa + 5u));
    for (unsigned i = 5u; i < kSoloValidateSiteSteal; ++i) vpatch[i] = 0x90;
    if (!WriteCode((void*)kSoloValidateSiteVa, vpatch, kSoloValidateSiteSteal)) {
#if !defined(LSS_UNIFIED_RUNTIME)
        WriteCode((void*)kMatySiteVa, g_matySaved, kMatySiteSteal);
        WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
        ++g_refusals;
        Log("ABORT could not patch SOLO minimum site 0x%08X (install incomplete)",
            kSoloValidateSiteVa);
        return false;
    }
    unsigned char vback[kSoloValidateSiteSteal];
    for (unsigned i = 0u; i < kSoloValidateSiteSteal; ++i) vback[i] = g_soloValidateSite[i];
    for (unsigned i = 0u; i < kSoloValidateSiteSteal; ++i) {
        if (vback[i] != vpatch[i]) {
#if !defined(LSS_UNIFIED_RUNTIME)
            WriteCode((void*)kSoloValidateSiteVa, g_soloValidateSaved, kSoloValidateSiteSteal);
            WriteCode((void*)kMatySiteVa, g_matySaved, kMatySiteSteal);
            WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
            VirtualFree(stub, 0, MEM_RELEASE);
            VirtualFree(mstub, 0, MEM_RELEASE);
            VirtualFree(vstub, 0, MEM_RELEASE);
            VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
            ++g_refusals;
            Log("ABORT SOLO minimum read-back verification failed at 0x%08X (install incomplete)",
                kSoloValidateSiteVa);
            return false;
        }
    }

    unsigned char hostRacepatch[kHostRaceReaderSiteSteal];
    hostRacepatch[0] = 0xE9;
    *(int*)(hostRacepatch + 1) = (int)(hostRacestubVa - (kHostRaceReaderSiteVa + kHostRaceReaderSiteSteal));
    if (!WriteCode((void*)kHostRaceReaderSiteVa, hostRacepatch, kHostRaceReaderSiteSteal)) {
#if !defined(LSS_UNIFIED_RUNTIME)
        WriteCode((void*)kSoloValidateSiteVa, g_soloValidateSaved, kSoloValidateSiteSteal);
        WriteCode((void*)kMatySiteVa, g_matySaved, kMatySiteSteal);
        WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
        ++g_refusals;
        Log("ABORT could not patch HostRace reader site 0x%08X (install incomplete)",
            kHostRaceReaderSiteVa);
        return false;
    }
    bool hostRacebackOk = true;
    for (unsigned i = 0u; i < kHostRaceReaderSiteSteal; ++i) {
        unsigned char actual = 0u;
        if (!ReadU8(kHostRaceReaderSiteVa + i, &actual) || actual != hostRacepatch[i]) {
            hostRacebackOk = false;
            break;
        }
    }
    if (!hostRacebackOk) {
#if !defined(LSS_UNIFIED_RUNTIME)
        WriteCode((void*)kHostRaceReaderSiteVa, g_hostRaceReaderSaved, kHostRaceReaderSiteSteal);
        WriteCode((void*)kSoloValidateSiteVa, g_soloValidateSaved, kSoloValidateSiteSteal);
        WriteCode((void*)kMatySiteVa, g_matySaved, kMatySiteSteal);
        WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
        VirtualFree(stub, 0, MEM_RELEASE);
        VirtualFree(mstub, 0, MEM_RELEASE);
        VirtualFree(vstub, 0, MEM_RELEASE);
        VirtualFree(hostRacestub, 0, MEM_RELEASE);
#endif
        ++g_refusals;
        Log("ABORT HostRace reader read-back verification failed at 0x%08X (install incomplete)",
            kHostRaceReaderSiteVa);
        return false;
    }

    // The pair is installed only after the existing four sites all passed read-back.
    // Both new detours replace complete seven-byte instructions; their E9 rel32 origin is
    // the end of the five-byte jump, with NOPs covering bytes five and six.
    hostRaceRaceBeforeStub = (unsigned char*)AllocNear(kHostRaceRaceBeforeSiteVa, 0x100u);
    if (!hostRaceRaceBeforeStub) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub, 0, 0, false, false);
        ++g_refusals;
        Log("ABORT could not allocate HostRace race pre-store stub at 0x%08X; install incomplete",
            kHostRaceRaceBeforeSiteVa);
        return false;
    }
    const unsigned hostRaceRaceBeforeStubVa = (unsigned)(ULONG_PTR)hostRaceRaceBeforeStub;
    const unsigned hostRaceRaceBeforeLen = BuildHostRaceRacePublishStub(
        hostRaceRaceBeforeStub, hostRaceRaceBeforeStubVa,
        (unsigned)(ULONG_PTR)&SlHostRaceRacePublishBeforeHandler,
        kHostRaceRaceBeforeResumeVa, kHostRaceRaceBeforeSiteBytes, kHostRaceRaceBeforeSiteSteal);
    if (!HostRaceRacePublishStubConsistent(hostRaceRaceBeforeStub, hostRaceRaceBeforeStubVa,
                                      hostRaceRaceBeforeLen,
                                      (unsigned)(ULONG_PTR)&SlHostRaceRacePublishBeforeHandler,
                                      kHostRaceRaceBeforeSiteBytes, kHostRaceRaceBeforeResumeVa)) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, 0, false, false);
        ++g_refusals;
        Log("ABORT HostRace race pre-store stub layout/rel32 failed stub=0x%08X len=%u",
            hostRaceRaceBeforeStubVa, hostRaceRaceBeforeLen);
        return false;
    }
    hostRaceRaceRestoreStub = (unsigned char*)AllocNear(kHostRaceRaceRestoreSiteVa, 0x100u);
    if (!hostRaceRaceRestoreStub) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, 0, false, false);
        ++g_refusals;
        Log("ABORT could not allocate HostRace race restore stub at 0x%08X; install incomplete",
            kHostRaceRaceRestoreSiteVa);
        return false;
    }
    const unsigned hostRaceRaceRestoreStubVa = (unsigned)(ULONG_PTR)hostRaceRaceRestoreStub;
    const unsigned hostRaceRaceRestoreLen = BuildHostRaceRacePublishStub(
        hostRaceRaceRestoreStub, hostRaceRaceRestoreStubVa,
        (unsigned)(ULONG_PTR)&SlHostRaceRacePublishRestoreHandler,
        kHostRaceRaceRestoreResumeVa, kHostRaceRaceRestoreSiteBytes, kHostRaceRaceRestoreSiteSteal);
    if (!HostRaceRacePublishStubConsistent(hostRaceRaceRestoreStub, hostRaceRaceRestoreStubVa,
                                      hostRaceRaceRestoreLen,
                                      (unsigned)(ULONG_PTR)&SlHostRaceRacePublishRestoreHandler,
                                      kHostRaceRaceRestoreSiteBytes, kHostRaceRaceRestoreResumeVa)) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, hostRaceRaceRestoreStub, false, false);
        ++g_refusals;
        Log("ABORT HostRace race restore stub layout/rel32 failed stub=0x%08X len=%u",
            hostRaceRaceRestoreStubVa, hostRaceRaceRestoreLen);
        return false;
    }
    if (!HostRaceRaceBeforeSiteBytesMatch() || !HostRaceRaceRestoreSiteBytesMatch()) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, hostRaceRaceRestoreStub, false, false);
        ++g_refusals;
        Log("ABORT HostRace race hook site changed during installation; install incomplete");
        return false;
    }
    unsigned char hostRaceRaceBeforePatch[kHostRaceRaceBeforeSiteSteal];
    hostRaceRaceBeforePatch[0] = 0xE9;
    *(int*)(hostRaceRaceBeforePatch + 1) =
        (int)(hostRaceRaceBeforeStubVa - (kHostRaceRaceBeforeSiteVa + 5u));
    hostRaceRaceBeforePatch[5] = 0x90;
    hostRaceRaceBeforePatch[6] = 0x90;
    if (!WriteCode((void*)kHostRaceRaceBeforeSiteVa, hostRaceRaceBeforePatch,
                   kHostRaceRaceBeforeSiteSteal)) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, hostRaceRaceRestoreStub, true, false);
        ++g_refusals;
        Log("ABORT could not patch HostRace race pre-store site; install incomplete");
        return false;
    }
    bool hostRaceRaceBeforeBackOk = true;
    for (unsigned i = 0u; i < kHostRaceRaceBeforeSiteSteal; ++i) {
        unsigned char actual = 0u;
        if (!ReadU8(kHostRaceRaceBeforeSiteVa + i, &actual) || actual != hostRaceRaceBeforePatch[i]) {
            hostRaceRaceBeforeBackOk = false;
            break;
        }
    }
    if (!hostRaceRaceBeforeBackOk) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, hostRaceRaceRestoreStub, true, false);
        ++g_refusals;
        Log("ABORT HostRace race pre-store read-back failed; install incomplete");
        return false;
    }
    unsigned char hostRaceRaceRestorePatch[kHostRaceRaceRestoreSiteSteal];
    hostRaceRaceRestorePatch[0] = 0xE9;
    *(int*)(hostRaceRaceRestorePatch + 1) =
        (int)(hostRaceRaceRestoreStubVa - (kHostRaceRaceRestoreSiteVa + 5u));
    hostRaceRaceRestorePatch[5] = 0x90;
    hostRaceRaceRestorePatch[6] = 0x90;
    if (!WriteCode((void*)kHostRaceRaceRestoreSiteVa, hostRaceRaceRestorePatch,
                   kHostRaceRaceRestoreSiteSteal)) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, hostRaceRaceRestoreStub, true, true);
        ++g_refusals;
        Log("ABORT could not patch HostRace race restore site; install incomplete");
        return false;
    }
    bool hostRaceRaceRestoreBackOk = true;
    for (unsigned i = 0u; i < kHostRaceRaceRestoreSiteSteal; ++i) {
        unsigned char actual = 0u;
        if (!ReadU8(kHostRaceRaceRestoreSiteVa + i, &actual) || actual != hostRaceRaceRestorePatch[i]) {
            hostRaceRaceRestoreBackOk = false;
            break;
        }
    }
    if (!hostRaceRaceRestoreBackOk) {
        HostRaceRaceRollbackFailedInstall(stub, mstub, vstub, hostRacestub,
                                     hostRaceRaceBeforeStub, hostRaceRaceRestoreStub, true, true);
        ++g_refusals;
        Log("ABORT HostRace race restore read-back failed; install incomplete");
        return false;
    }

    g_stub = stub;
    g_installed = true;
    Log("INSTALLED site=0x%08X steal=%u stub=0x%08X len=%u "
        "condition=arg{0,1}+one_occupied_row+placeholder+team_pair{0,1}+team_clamp{0,1}",
        kSiteVa, kSiteSteal, (unsigned)(ULONG_PTR)stub, len);
    g_matyStub = mstub;
    g_matyInstalled = true;
    Log("MATYFIX_INSTALLED site=0x%08X steal=%u stub=0x%08X len=%u "
        "condition=maty_pair_removed_before_mod_validate+provenance_gi",
        kMatySiteVa, kMatySiteSteal, (unsigned)(ULONG_PTR)mstub, mlen);
    g_soloValidateStub = vstub;
    g_soloValidateInstalled = true;
    Log("SOLO_VALIDATE_INSTALLED site=0x%08X steal=%u stub=0x%08X len=%u "
        "condition=StartGame+frozen_local_SOLO+stable_exact_one_host+occupancy1+teams1",
        kSoloValidateSiteVa, kSoloValidateSiteSteal, vstubVa, vlen);
    g_hostRaceReaderStub = hostRacestub;
    g_hostRaceReaderInstalled = true;
    Log("HOST_RACE_READER_INSTALLED site=0x%08X steal=%u stub=0x%08X len=%u "
        "condition=failed_header+frozen_local_SOLO_or_AI+unique_current_human_PlayerUID+"
        "selected_SBP_resolver_match+paired_key_cursor",
        kHostRaceReaderSiteVa, kHostRaceReaderSiteSteal, hostRacestubVa, hostRacelen);
    g_hostRaceRaceBeforeStub = hostRaceRaceBeforeStub;
    g_hostRaceRaceBeforeInstalled = true;
    Log("HOST_RACE_RACE_PUBLISH_PRE_INSTALLED site=0x%08X steal=%u stub=0x%08X len=%u "
        "condition=frozen_local_SOLO_or_AI+unique_current_human_PlayerUID_row+native_bag_roundtrip",
        kHostRaceRaceBeforeSiteVa, kHostRaceRaceBeforeSiteSteal, hostRaceRaceBeforeStubVa,
        hostRaceRaceBeforeLen);
    g_hostRaceRaceRestoreStub = hostRaceRaceRestoreStub;
    g_hostRaceRaceRestoreInstalled = true;
    Log("HOST_RACE_RACE_PUBLISH_RESTORE_INSTALLED site=0x%08X steal=%u stub=0x%08X len=%u "
        "condition=same_thread_frame_row+replacement_still_present",
        kHostRaceRaceRestoreSiteVa, kHostRaceRaceRestoreSiteSteal, hostRaceRaceRestoreStubVa,
        hostRaceRaceRestoreLen);
    return true;
}

void Uninstall() {
    LogSummary();
    // The engine state this module repaired is put back first, and only while it is still
    // this module's - see MatyUndoRepair.
    const int undone = MatyRollback();
    if (undone) Log("MATYFIX_ROLLBACK restored=%d pair=%d end=%d", undone, undone & 1, undone & 2);
    if (!g_installed && !g_matyInstalled && !g_soloValidateInstalled && !g_hostRaceReaderInstalled &&
        !g_hostRaceRaceBeforeInstalled && !g_hostRaceRaceRestoreInstalled) {
        if (g_stub) { VirtualFree(g_stub, 0, MEM_RELEASE); g_stub = 0; }
        if (g_matyStub) { VirtualFree(g_matyStub, 0, MEM_RELEASE); g_matyStub = 0; }
        if (g_soloValidateStub) { VirtualFree(g_soloValidateStub, 0, MEM_RELEASE); g_soloValidateStub = 0; }
        if (g_hostRaceReaderStub) { VirtualFree(g_hostRaceReaderStub, 0, MEM_RELEASE); g_hostRaceReaderStub = 0; }
        if (g_hostRaceRaceBeforeStub) {
            VirtualFree(g_hostRaceRaceBeforeStub, 0, MEM_RELEASE); g_hostRaceRaceBeforeStub = 0;
        }
        if (g_hostRaceRaceRestoreStub) {
            VirtualFree(g_hostRaceRaceRestoreStub, 0, MEM_RELEASE); g_hostRaceRaceRestoreStub = 0;
        }
        return;
    }
    WriteCode((void*)kSiteVa, g_saved, kSiteSteal);
    if (g_matyStub) WriteCode((void*)kMatySiteVa, g_matySaved, kMatySiteSteal);
    if (g_soloValidateStub)
        WriteCode((void*)kSoloValidateSiteVa, g_soloValidateSaved, kSoloValidateSiteSteal);
    if (g_hostRaceReaderStub)
        WriteCode((void*)kHostRaceReaderSiteVa, g_hostRaceReaderSaved, kHostRaceReaderSiteSteal);
    if (g_hostRaceRaceRestoreStub)
        WriteCode((void*)kHostRaceRaceRestoreSiteVa, g_hostRaceRaceRestoreSaved,
                  kHostRaceRaceRestoreSiteSteal);
    if (g_hostRaceRaceBeforeStub)
        WriteCode((void*)kHostRaceRaceBeforeSiteVa, g_hostRaceRaceBeforeSaved,
                  kHostRaceRaceBeforeSiteSteal);
    if (g_stub) VirtualFree(g_stub, 0, MEM_RELEASE);
    if (g_matyStub) VirtualFree(g_matyStub, 0, MEM_RELEASE);
    if (g_soloValidateStub) VirtualFree(g_soloValidateStub, 0, MEM_RELEASE);
    if (g_hostRaceReaderStub) VirtualFree(g_hostRaceReaderStub, 0, MEM_RELEASE);
    if (g_hostRaceRaceBeforeStub) VirtualFree(g_hostRaceRaceBeforeStub, 0, MEM_RELEASE);
    if (g_hostRaceRaceRestoreStub) VirtualFree(g_hostRaceRaceRestoreStub, 0, MEM_RELEASE);
    g_stub = 0;
    g_matyStub = 0;
    g_soloValidateStub = 0;
    g_hostRaceReaderStub = 0;
    g_hostRaceRaceBeforeStub = 0;
    g_hostRaceRaceRestoreStub = 0;
    g_installed = false;
    g_matyInstalled = false;
    g_soloValidateInstalled = false;
    g_hostRaceReaderInstalled = false;
    g_hostRaceRaceBeforeInstalled = false;
    g_hostRaceRaceRestoreInstalled = false;
    Log("UNINSTALLED original bytes restored");
}

// ===========================================================================
// 10. the stub-read self-test: an exact ESP model of the emitted bytes
// ===========================================================================
// A byte dump cannot see a wrong displacement, so this walks the bytes BuildStub
// actually emitted with an exact model of ESP (pushfd 4, pushad 32, the argument push
// 4, `add esp,4`, `popad` 32, `popfd` 4) and asks one question for every memory
// operand: does the address it computes name what the design says it names?
//
// Returns 0 when everything lines up, or a detail code naming the first mismatch.
int StubReadSelfTest(char* detail, unsigned cap) {
    unsigned char code[128];
    const unsigned stubVa = 0x10000000u;      // any address: only the rel32 field bends to it
    const unsigned len = BuildStub(code, stubVa);
    detail[0] = '\0';

    const unsigned entryEsp = 0x00200000u;
    const unsigned blockBase = entryEsp - 4u - 32u;   // pushfd (4) + pushad (32)

    struct Skeleton { unsigned off; unsigned char bytes[4]; unsigned n; };
    const Skeleton skeleton[] = {
        { 0,                     { 0x9C, 0x00, 0x00, 0x00 }, 1 },   // pushfd
        { 1,                     { 0x60, 0x00, 0x00, 0x00 }, 1 },   // pushad
        { 2,                     { 0x55, 0x00, 0x00, 0x00 }, 1 },   // push ebp
        { 3,                     { 0xB8, 0x00, 0x00, 0x00 }, 1 },   // mov eax,<handler>
        { kStubOffCall,          { 0xFF, 0xD0, 0x00, 0x00 }, 2 },   // call eax
        { kStubOffAddEsp,        { 0x83, 0xC4, (unsigned char)kStubArgBytes, 0x00 }, 3 },
        { kStubOffPopad,         { 0x61, 0x00, 0x00, 0x00 }, 1 },   // popad
        { kStubOffPopfd,         { 0x9D, 0x00, 0x00, 0x00 }, 1 },   // popfd
        { kStubOffReplay1,       { 0x8B, 0xFE, 0x00, 0x00 }, 2 },   // mov edi,esi
        { kStubOffReplay2,       { 0x89, 0x75, 0xEC, 0x00 }, 3 },   // mov [ebp-0x14],esi
        { kStubOffJmpResume,     { 0xE9, 0x00, 0x00, 0x00 }, 1 },   // jmp rel32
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

    // 1. the ONE argument push is `push ebp`: the handler is handed the builder's frame.
    {
        if (code[2] != 0x55) {
            char t[96];
            wsprintfA(t, "stub_arg_push_wrong[%02X]", (unsigned)code[2]);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 2;
        }
        const unsigned espAtCall = blockBase - 4u;      // after `push ebp`
        if (espAtCall + 4u != blockBase) {              // the argument sits at [esp]
            char t[96];
            wsprintfA(t, "stub_arg_slot_wrong[%08X]", espAtCall);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 2;
        }
    }

    // 2. `add esp,4` must bring ESP back to the block base, and the operand byte must be
    //    the argument size (4) - not 8: this stub pushes one argument, not two.
    {
        const unsigned espAfterAdd = blockBase - 4u + 4u;
        if (espAfterAdd != blockBase) {
            char t[96];
            wsprintfA(t, "stub_add_esp_wrong[%08X want %08X]", espAfterAdd, blockBase);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 3;
        }
    }

    // 3. `popad` must leave ESP exactly at the saved flags, so that `popfd` both loads
    //    the ENTRY flags and restores the entry ESP - the two halves of flag- and
    //    stack-exactness in one instruction.
    {
        const unsigned espAfterPopad = blockBase + 32u;
        if (espAfterPopad != entryEsp - 4u) {
            char t[96];
            wsprintfA(t, "stub_popad_esp_wrong[%08X want %08X]", espAfterPopad, entryEsp - 4u);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 4;
        }
        if (espAfterPopad + 4u != entryEsp) {           // popfd consumes exactly that slot
            char t[96];
            wsprintfA(t, "stub_popfd_esp_wrong[%08X want %08X]", espAfterPopad + 4u, entryEsp);
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 4;
        }
    }

    // 4. the replayed store must target [ebp-0x14] - the slot the engine's own
    //    `mov [ebp-0x14],esi` writes, which is what the replay claims to reproduce.
    {
        if (code[kStubOffReplay2 + 2] != (unsigned char)(0 - (int)kFrameReplaySlotOffset)) {
            char t[96];
            wsprintfA(t, "stub_replay_disp_wrong[%02X want %02X]", (unsigned)code[kStubOffReplay2 + 2],
                      (unsigned char)(0 - (int)kFrameReplaySlotOffset));
            for (unsigned i = 0; t[i] && i + 1 < cap; ++i) detail[i] = t[i], detail[i + 1] = '\0';
            return 5;
        }
    }
    return 0;
}

// ===========================================================================
// 11. the synthetic frame and table the self-tests drive
// ===========================================================================
struct FrameBlock { unsigned char b[0x400]; };

// --- "did the handler write the frame?" is a CONTENT question -----------------
// The block is filled with 0xCD and three dwords are stored into it, so `n` = "how many
// bytes are not 0xCD" LOOKS like a frame-write test - and it is not one: a dword the test
// itself stored can legitimately contain a 0xCD byte, and then `n` is short by that byte
// with nothing written at all. That is exactly what made the row-fix check fail
// intermittently (`detail=21`) on a run whose whole path was otherwise byte-identical to
// a passing one: the last case stores the READ-ONLY PROBE PAGE's address into the frame's
// table-begin slot, and in that run one byte of that address was 0xCD. The check therefore
// compares the block against the IMAGE BuildTestFrame wrote (the fill plus those three
// dwords), which is content, and `n` is kept only as the diagnostic it always was.
FrameBlock g_frameRef;                    // the image BuildTestFrame last wrote
const FrameBlock* g_frameRefAt = 0;       // ... and the block it wrote it into
bool g_frameWatch = false;                // sticky detection: armed by RowFixSelfTest only
unsigned g_frameStray = 0;                // bytes found written BETWEEN two builds
unsigned g_frameStrayOff = 0xFFFFFFFFu;   // ... the first such offset
unsigned g_frameStrayCase = 0;            // ... and the sub-case that ran when it happened
unsigned g_frameNonCd = 0;                // diagnostic: bytes that are not 0xCD
unsigned g_rowFixCase = 0;                // which sub-case of the row-fix check is running

void BuildTestFrame(FrameBlock* f, unsigned arg, unsigned beginVa, unsigned count,
                    unsigned /*reserved*/ = 0u) {
    if (g_frameWatch && g_frameRefAt == f) {
        // Before rebuilding the test frame, compare it with the prior expected image
        // so an intervening write cannot be hidden by the fill.
        for (unsigned i = 0; i < sizeof(f->b); ++i) {
            if (f->b[i] != g_frameRef.b[i]) {
                ++g_frameStray;
                if (g_frameStrayOff == 0xFFFFFFFFu) g_frameStrayOff = i;
                if (g_frameStrayCase == 0u) g_frameStrayCase = g_rowFixCase > 0u ? g_rowFixCase - 1u : 0u;
            }
        }
    }
    for (unsigned i = 0; i < sizeof(f->b); ++i) f->b[i] = 0xCD;   // a byte the handler must not write
    *(unsigned*)(f->b + kTestBlockFrameOff + kFrameArgOffset) = arg;                       // [frame+8]
    *(unsigned*)(f->b + kTestBlockFrameOff - kFrameTableBeginOffset) = beginVa;            // [frame-0x1E8]
    *(unsigned*)(f->b + kTestBlockFrameOff - kFrameTableCountOffset) = count;              // [frame-0x1E0]
    g_frameRef = *f;                       // exactly what this block now holds, byte for byte
    g_frameRefAt = f;
}

unsigned FrameBlockBase(const FrameBlock* f) { return (unsigned)(ULONG_PTR)f->b; }
unsigned FrameBlockFrame(const FrameBlock* f) { return FrameBlockBase(f) + kTestBlockFrameOff; }

// How many bytes of `f` differ from the image the test wrote into it, and where - so a
// failure names the OFFSETS instead of only a count.
unsigned FrameStrayBytes(const FrameBlock* f) {
    if (g_frameRefAt != f) return 0u;
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(f->b); ++i) if (f->b[i] != g_frameRef.b[i]) ++n;
    return n;
}
unsigned FrameStrayOffsets(const FrameBlock* f, unsigned* out, unsigned cap) {
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(f->b); ++i) {
        if (g_frameRefAt == f && f->b[i] != g_frameRef.b[i]) {
            if (n < cap) out[n] = i;
            ++n;
        }
    }
    return n;
}

// The synthetic 0xC8 table: kMaxRows+2 rows, a canary run on each side, and a
// distinctive value in every field the module must NOT touch.
const unsigned kTestRows    = kMaxRows + 2u;
const unsigned kTestCanary  = 0x40u;
const unsigned char kRowPattern   = 0xA5u;
const unsigned kTestFlagOffset    = 0x124u;   // the gate's per-member flag byte (start eligibility)
const unsigned kTestBlobOffset    = 0x84u;    // the row's sub-container
const unsigned kTestOrdinalOffset = 0x98u;    // the row's ordinal / slot id

struct TableBuf {
    unsigned char before[kTestCanary];
    unsigned char rows[kTestRows * 0xC8];
    unsigned char after[kTestCanary];
};
TableBuf g_testTable;              // .bss: no stack pressure, shared by the tests
TableBuf g_testTablePristine;      // ... and its "nothing written yet" reference image

void BuildTestTable(TableBuf* t) {
    unsigned char* p = (unsigned char*)t;
    for (unsigned i = 0; i < sizeof(*t); ++i) p[i] = kRowPattern;
    for (unsigned i = 0; i < kTestRows; ++i) {
        unsigned char* row = t->rows + i * kRowStride;
        *(unsigned*)(row + 0x00) = 7;                       // a kind the whitelist rejects
        *(unsigned*)(row + kRowUidLoOffset) = kUnset;
        *(unsigned*)(row + kRowUidHiOffset) = kUnset;
        *(unsigned*)(row + kRowTeamOffset) = 0;
        *(unsigned*)(row + kTestBlobOffset) = 0x51B0B000u + i;   // must never be touched
        *(unsigned*)(row + kTestOrdinalOffset) = 0x1000u + i;    // must never be touched
        *(unsigned char*)(row + kTestFlagOffset) = 1;            // must never be touched
        // Seed valid race IDs in the default test table so negative cases isolate
        // the intended row and guard behavior.
        *(unsigned*)(row + kRowRaceIdOffset) = i % kRaceCount;
    }
    // The reference image is taken AFTER the build, so "touched" measures the write
    // and not the pattern fill.
    g_testTablePristine = *t;
}
// Taken again after the caller has configured its rows (SetRow), so the diff measures
// the HANDLER's write against the table as the test built it - never against the
// defaults.
void TableSnapshot() { g_testTablePristine = g_testTable; }
// Check whether an offset names the single declared race-ID dword.
bool IsRowRaceOffset(unsigned off, unsigned row) {
    const unsigned lo = kTestCanary + row * kRowStride + kRowRaceIdOffset;
    return off >= lo && off < lo + 4u;
}
// Accept only declared frame writes whose values still match their records.
bool IsDeclaredFrameWrite(const FrameBlock* f, unsigned off) {
    const unsigned va = FrameBlockBase(f) + off;
    for (unsigned i = 0; i < g_raceFrameWrites && i < 8u; ++i) {
        if (g_raceFrameWriteVa[i] == va) {
            return (unsigned)(unsigned char)f->b[off] ==
                   (g_raceFrameWriteVal[i] & 0xFFu);
        }
    }
    return false;
}
unsigned TableBase(const TableBuf* t) { return (unsigned)(ULONG_PTR)t->rows; }
unsigned TableRow(const TableBuf* t, unsigned i) { return TableBase(t) + i * kRowStride; }
void SetRow(TableBuf* t, unsigned i, unsigned kind, unsigned lo, unsigned hi, unsigned team) {
    unsigned char* row = t->rows + i * kRowStride;
    *(unsigned*)(row + 0x00) = kind;
    *(unsigned*)(row + kRowUidLoOffset) = lo;
    *(unsigned*)(row + kRowUidHiOffset) = hi;
    *(unsigned*)(row + kRowTeamOffset) = team;
}
// How many bytes differ from the freshly built table - canaries included.
unsigned TableTouched(const TableBuf* t) {
    const unsigned char* a = (const unsigned char*)t;
    const unsigned char* b = (const unsigned char*)&g_testTablePristine;
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(*t); ++i) if (a[i] != b[i]) ++n;
    return n;
}
// The offsets (relative to the whole buffer) that differ - so a test can assert that
// EXACTLY the two designed dwords moved and nothing else did.
unsigned TableDiffOffsets(const TableBuf* t, unsigned* out, unsigned cap) {
    const unsigned char* a = (const unsigned char*)t;
    const unsigned char* b = (const unsigned char*)&g_testTablePristine;
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(*t); ++i) {
        if (a[i] != b[i]) {
            if (n < cap) out[n] = i;
            ++n;
        }
    }
    return n;
}

// Return the first row with a team outside {0,1}, or count when none remain.
// The bounded histogram requires every visited team to be in that set.
unsigned FirstOutOfRangeTeam(const TableBuf* t, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        if (*(const unsigned*)(t->rows + i * kRowStride + kRowTeamOffset) > kMaxOccupiedTeam) return i;
    }
    return count;
}

// ===========================================================================
// 11b. THE BUILDER'S OWN LOOP, as arithmetic on the synthetic frame
// ===========================================================================
// Four engine instructions, replayed on the frame a case just used - and nothing else:
//
//   0x00446443  mov  ebx,[ebp-0x1E0]      ; ebx := the table's count
//   0x00446449  mov  [ebp-0x40],ebx       ; *** the loop's BOUND := ebx ***
//   0x00446490  xor eax,eax / lea edi,[ebp-0x3C] / stosd / stosd
//                                         ; hist[0], hist[1] := 0  -  TWO dwords
//   0x00446517  mov  eax,[ebx+0x68]       ; the row's TEAM
//   0x0044651A  lea  eax,[ebp+eax*4-0x3C] ; &hist[team]
//   0x0044651E  inc  dword ptr [eax]      ; *** hist[team]++ ***
//   0x0044689C  cmp  eax,[ebp-0x40]       ; the exit test: i vs the BOUND
//
// A team of -1 aliases the saved bound. Model that write and report both
// histogram cells so callers can distinguish count from count + k.
//
// It writes into the frame ON PURPOSE - the three cells above are the engine's own, not
// the handler's - so it is only ever called on a frame whose content verdict has already
// been taken.
unsigned EngineLoopBound(const unsigned long* frame, unsigned count, unsigned* hist0, unsigned* hist1) {
    unsigned char* base = (unsigned char*)frame;
    unsigned* bound = (unsigned*)(base - kFrameBoundOffset);            // 0x00446449
    unsigned* hist  = (unsigned*)(base - kFrameHistOffset);             // 0x00446490, hist[0]
    *bound = count;                                                     // 0x00446443 + 0x00446449
    hist[0] = 0u; hist[1] = 0u;                                         // ... and hist[1]
    const unsigned char* table =
        *(const unsigned char* const*)(base - kFrameTableBeginOffset);  // [ebp-0x1E8]
    for (unsigned i = 0; i < count; ++i) {
        const unsigned team = *(const unsigned*)(table + i * kRowStride + kRowTeamOffset);
        // `lea eax,[ebp+eax*4-0x3C] / inc dword ptr [eax]` - the index is SIGNED, so a team
        // of -1 lands one dword below hist[0], which is the bound.
        unsigned* cell = (unsigned*)(base - kFrameHistOffset + (int)team * 4);
        ++*cell;                                                        // 0x0044651E
    }
    if (hist0) *hist0 = hist[0];
    if (hist1) *hist1 = hist[1];
    return *bound;                                                      // what 0x0044689C compares
}

// Exercise the clamp with a synthetic frame and row table, including the
// engine loop arithmetic; return a named detail on failure.
//
// Cover an invalid table before and after the handler and an already-valid
// table. Assert the loop bound, histogram cells and exact modified bytes.
int RowLoopBoundCheck(unsigned* detail) {
    *detail = 0;
    FrameBlock boundFrame;
    SlScan s;
    const unsigned begin = TableBase(&g_testTable);
    unsigned hist0 = 0, hist1 = 0;

    // The frame block below is this check's own, and the check writes the bound and the two
    // histogram cells in it on purpose - so the sticky frame watch is off and the reference
    // pointer is this block's, never the caller's.
    g_frameWatch = false;

    // Inspect the input table before invoking the handler.
    BuildTestTable(&g_testTable);
    SetRow(&g_testTable, 0, 0, 0x9C4132u, 0u, kUnset);
    SetRow(&g_testTable, 1, 0, kUnset, kUnset, kUnset);
    SetRow(&g_testTable, 2, 0, kUnset, kUnset, kUnset);
    TableSnapshot();
    BuildTestFrame(&boundFrame, kHostStartArg, begin, 3u, 0);
    const unsigned defectBound = EngineLoopBound((const unsigned long*)FrameBlockFrame(&boundFrame),
                                                 3u, &hist0, &hist1);
    if (defectBound != 3u + 3u) { *detail = 31; return 0; }   // bound = count + k, k = 3
    if (hist0 != 0u || hist1 != 0u) { *detail = 31; return 0; }  // not one row reached a real cell
    if (TableTouched(&g_testTable) != 0u) { *detail = 31; return 0; }  // nothing ran, nothing moved
    if (*(const unsigned*)(boundFrame.b + kTestBlockFrameOff - kFrameBoundOffset) != defectBound)
        { *detail = 31; return 0; }        // the bound really is the cell the inc wrote

    // Apply the handler to that table.
    BuildTestFrame(&boundFrame, kHostStartArg, begin, 3u, 0);
    if (RunFixUp((const unsigned long*)FrameBlockFrame(&boundFrame), &s) != kSlOk) { *detail = 32; return 0; }
    if (s.count != 3u || s.occupied != 1u || s.row != 1u) { *detail = 32; return 0; }
    if (s.teamClamped != 1u) { *detail = 32; return 0; }    // ONLY the second placeholder was left
    if (FirstOutOfRangeTeam(&g_testTable, 3u) != 3u) { *detail = 33; return 0; }   // THE POST-CONDITION
    if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowTeamOffset) != kCanonicalTeam)
        { *detail = 33; return 0; }
    if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowKindOffset) != kKindSpare ||
        *(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowTeamOffset) != 1u) { *detail = 33; return 0; }
    if (*(unsigned*)(g_testTable.rows + 2 * kRowStride + kRowTeamOffset) != kClampedTeam)
        { *detail = 33; return 0; }
    {
        unsigned offs[64];
        const unsigned n = TableDiffOffsets(&g_testTable, offs, 64);
        const unsigned relOcc = kTestCanary + 0u * kRowStride;
        const unsigned relPh  = kTestCanary + 1u * kRowStride;
        const unsigned relPh2 = kTestCanary + 2u * kRowStride;
        bool occTeam = false, phKind = false, phTeam = false, ph2Team = false, outside = false;
        for (unsigned k = 0; k < n; ++k) {
            const unsigned o = offs[k];
            if (o >= relOcc + kRowTeamOffset && o < relOcc + kRowTeamOffset + 4u) occTeam = true;
            else if (o >= relPh + kRowKindOffset && o < relPh + kRowKindOffset + 4u) phKind = true;
            else if (o >= relPh + kRowTeamOffset && o < relPh + kRowTeamOffset + 4u) phTeam = true;
            else if (o >= relPh2 + kRowTeamOffset && o < relPh2 + kRowTeamOffset + 4u) ph2Team = true;
            else outside = true;
        }
        if (n == 0u || n > 16u || outside || !occTeam || !phKind || !phTeam || !ph2Team)
            { *detail = 34; return 0; }
    }
    BuildTestFrame(&boundFrame, kHostStartArg, begin, 3u, 0);
    const unsigned fixedBound = EngineLoopBound((const unsigned long*)FrameBlockFrame(&boundFrame),
                                                3u, &hist0, &hist1);
    if (fixedBound != 3u) { *detail = 35; return 0; }        // i == bound fires at i == count
    if (hist0 + hist1 != 3u) { *detail = 35; return 0; }     // every row in an OWNED cell
    // ... and the sim's writes stayed inside the three cells: the bound moved and hist[] moved,
    // nothing else in the block did. The three cells are 12 bytes and EVERY one of them differs
    // from the 0xCD fill image, so the buffer is sized for all twelve.
    {
        unsigned offs[16] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                              0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                              0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                              0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        const unsigned n = FrameStrayOffsets(&boundFrame, offs, 16u);
        const unsigned lo = kTestBlockFrameOff - kFrameBoundOffset;          // [ebp-0x40]
        const unsigned hi = kTestBlockFrameOff - kFrameHistOffset + 8u;      // past hist[1] [ebp-0x38]
        if (n == 0u || n > 12u) { *detail = 35; return 0; }
        for (unsigned k = 0; k < n; ++k) {
            if (offs[k] < lo || offs[k] >= hi) { *detail = 35; return 0; }
        }
    }

    // The clamp writes nothing to an already-legal table.
    BuildTestTable(&g_testTable);
    SetRow(&g_testTable, 0, 0, 0x9C4132u, 0u, 0u);
    SetRow(&g_testTable, 1, 0, kUnset, kUnset, 1u);
    SetRow(&g_testTable, 2, 2, kUnset, kUnset, 1u);
    TableSnapshot();
    BuildTestFrame(&boundFrame, kHostStartArg, begin, 3u, 0);
    if (EngineLoopBound((const unsigned long*)FrameBlockFrame(&boundFrame), 3u, &hist0, &hist1) != 3u)
        { *detail = 36; return 0; }                          // already == count, before the handler
    BuildTestFrame(&boundFrame, kHostStartArg, begin, 3u, 0);
    if (RunFixUp((const unsigned long*)FrameBlockFrame(&boundFrame), &s) != kSlOk) { *detail = 36; return 0; }
    if (s.teamClamped != 0u) { *detail = 36; return 0; }     // the clamp did not write
    if (FirstOutOfRangeTeam(&g_testTable, 3u) != 3u) { *detail = 36; return 0; }
    for (unsigned i = 0; i < 3u; ++i) {
        const unsigned char* row = g_testTable.rows + i * kRowStride;
        const unsigned char* ref = g_testTablePristine.rows + i * kRowStride;
        for (unsigned b = 0; b < 4u; ++b) {
            if (row[kRowTeamOffset + b] != ref[kRowTeamOffset + b]) { *detail = 36; return 0; }
        }
    }
    BuildTestFrame(&boundFrame, kHostStartArg, begin, 3u, 0);
    if (EngineLoopBound((const unsigned long*)FrameBlockFrame(&boundFrame), 3u, &hist0, &hist1) != 3u)
        { *detail = 36; return 0; }
    if (hist0 + hist1 != 3u) { *detail = 36; return 0; }
    return 1;      // the whole proof holds; *detail is 0
}

// ===========================================================================
// 12. the row-fix self-test: the REAL handler, every guard, no game
// ===========================================================================
// Drives the real handler (and, for the ABI, the real emitted stub - see 13) against
// a synthetic builder frame and a synthetic copy. Every case asserts three things:
// which guard fired, that the table is byte-for-byte as built when it did, and - for
// the acting cases - that EXACTLY the designed dwords changed. THE POST-CONDITION every
// acting case is also measured against: when the handler returns, EVERY row's +0x68 lies
// inside {0,1}, which is what leaves the builder's loop bound at [ebp-0x40] alone.
int RowFixSelfTest(unsigned* detail) {
    *detail = 0;
    FrameBlock frame;
    unsigned fail = 0;
    const unsigned begin = TableBase(&g_testTable);
    // From here on BuildTestFrame verifies, BEFORE it refills, that the block still holds
    // the image its previous call wrote - so every case, not only the last one, is a place
    // where a write into the frame is caught.
    g_frameRefAt = 0;
    g_frameWatch = true;
    g_frameStray = 0; g_frameStrayOff = 0xFFFFFFFFu; g_frameStrayCase = 0; g_frameNonCd = 0;

    // ---- 1. THE ACTING CASE: 3 rows, one occupied (kind 0 / uid set / team 0), two
    //         placeholders -> row 1 becomes kind 2 on team 1, and NOTHING else moves.
    g_rowFixCase = 1u;
    BuildTestTable(&g_testTable);
    SetRow(&g_testTable, 0, 0, 0x9C4132u, 0u, 0u);
    SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
    SetRow(&g_testTable, 2, 0, kUnset, kUnset, 0u);
    TableSnapshot();
    BuildTestFrame(&frame, kHostStartArg, begin, 3u, 0);
    SlScan s1;
    int c1 = RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s1);
    if (c1 != kSlOk) fail = 1;
    else if (s1.row != 1u || s1.team != 1u || s1.occupied != 1u || s1.occupiedTeam != 0u) fail = 1;
    else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowKindOffset) != kKindSpare) fail = 1;
    else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowTeamOffset) != 1u) fail = 1;
    else {
        unsigned offs[64];
        const unsigned n = TableDiffOffsets(&g_testTable, offs, 64);
        // Only the declared kind, team and applicable race dwords may change; require
        // each expected row-fix field to change and reject all other byte differences.
        const unsigned rel = kTestCanary + 1u * kRowStride;
        bool inKind = false, inTeam = false, outside = false;
        unsigned raceRows = 0;
        for (unsigned k = 0; k < n; ++k) {
            const unsigned o = offs[k];
            if (o >= rel + kRowKindOffset && o < rel + kRowKindOffset + 4u) inKind = true;
            else if (o >= rel + kRowTeamOffset && o < rel + kRowTeamOffset + 4u) inTeam = true;
            else if (IsRowRaceOffset(o, 0u)) ++raceRows;
            else if (IsRowRaceOffset(o, 1u)) ++raceRows;
            else if (IsRowRaceOffset(o, 2u)) ++raceRows;
            else outside = true;
        }
        if (n == 0u || n > 16u || outside || !inKind || !inTeam || raceRows > 4u) fail = 2;
        // ... AND THE POST-CONDITION: no visited row kept a team outside {0,1}, which is what
        // leaves the builder's loop bound at [ebp-0x40] untouched.
        if (!fail && FirstOutOfRangeTeam(&g_testTable, 3u) != 3u) fail = 2;
        // ... and the two untouched fields the engine still reads from this row are
        // byte-for-byte the engine's own values.
        if (!fail) {
            if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowUidLoOffset) != kUnset ||
                *(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowUidHiOffset) != kUnset) fail = 3;
            else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kTestBlobOffset) != 0x51B0B001u) fail = 3;
            else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kTestOrdinalOffset) != 0x1001u) fail = 3;
            else if (*(unsigned char*)(g_testTable.rows + 1 * kRowStride + kTestFlagOffset) != 1) fail = 3;
        }
    }

    // ---- 2. the occupied row on team 1: the new row must take team 0
    if (!fail) {
        g_rowFixCase = 2u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, 1u);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 1u);
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlOk) fail = 4;
        else if (s.team != 0u || s.row != 1u) fail = 4;
        else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowTeamOffset) != 0u) fail = 4;
    }

    // ---- 3. THE NEGATIVE CASE THE SCOPING EXISTS FOR: two occupied rows (a 2-human
    //         lobby) -> occupied_not_one, and the copy is byte-for-byte untouched.
    if (!fail) {
        g_rowFixCase = 3u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, 0u);
        SetRow(&g_testTable, 1, 0, 0x88u, 0u, 1u);
        SetRow(&g_testTable, 2, 0, kUnset, kUnset, 1u);
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 3u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseOccupiedNotOne) fail = 5;
        else if (TableTouched(&g_testTable) != 0) fail = 5;
    }

    // ---- 4. zero occupied rows -> occupied_not_one, nothing written
    if (!fail) {
        g_rowFixCase = 4u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, kUnset, kUnset, 0u);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 1u);
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseOccupiedNotOne) fail = 6;
        else if (TableTouched(&g_testTable) != 0) fail = 6;
    }

    // ---- 5. no placeholder row at all -> no_placeholder, nothing written
    if (!fail) {
        g_rowFixCase = 5u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, 0u);
        SetRow(&g_testTable, 1, 2, kUnset, kUnset, 1u);        // a kind-2 spare is NOT a placeholder
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseNoPlaceholder) fail = 7;
        else if (TableTouched(&g_testTable) != 0) fail = 7;
    }

    // ---- 6. NORMALISATION: the occupied row's team is outside {0,1} (here the -1 the
    //         live one-human table reads) -> the occupied row's team becomes 0 and the
    //         placeholder takes 1. Exactly the two ROWS' two dwords move.
    if (!fail) {
        g_rowFixCase = 6u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, kUnset);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlOk) fail = 8;
        else if (s.normalizeOccupied != 1u || s.team != 1u || s.row != 1u) fail = 8;
        else if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowTeamOffset) != kCanonicalTeam) fail = 8;
        else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowKindOffset) != kKindSpare) fail = 8;
        else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowTeamOffset) != 1u) fail = 8;
        else {
            unsigned offs[64];
            const unsigned n = TableDiffOffsets(&g_testTable, offs, 64);
            const unsigned relOcc = kTestCanary + 0u * kRowStride;
            const unsigned relPh  = kTestCanary + 1u * kRowStride;
            bool inOccTeam = false, inPhKind = false, inPhTeam = false, outside = false;
            unsigned raceRows = 0;
            for (unsigned k = 0; k < n; ++k) {
                const unsigned o = offs[k];
                if (o >= relOcc + kRowTeamOffset && o < relOcc + kRowTeamOffset + 4u) inOccTeam = true;
                else if (o >= relPh + kRowKindOffset && o < relPh + kRowKindOffset + 4u) inPhKind = true;
                else if (o >= relPh + kRowTeamOffset && o < relPh + kRowTeamOffset + 4u) inPhTeam = true;
                else if (IsRowRaceOffset(o, 0u) || IsRowRaceOffset(o, 1u)) ++raceRows;
                else outside = true;
            }
            if (n == 0u || n > 20u || outside || !inOccTeam || !inPhKind || !inPhTeam ||
                raceRows > 4u) fail = 8;
            // ... and the occupied row's uid pair and its own untouched fields are intact
            if (!fail) {
                if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowUidLoOffset) != 0x77u ||
                    *(unsigned*)(g_testTable.rows + 0 * kRowStride + kTestOrdinalOffset) != 0x1000u ||
                    *(unsigned char*)(g_testTable.rows + 0 * kRowStride + kTestFlagOffset) != 1) fail = 8;
            }
        }
    }

    // ---- 7. NORMALISATION with a legal but non-canonical team (5): same outcome
    if (!fail) {
        g_rowFixCase = 7u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, 5u);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlOk) fail = 9;
        else if (s.normalizeOccupied != 1u || s.team != 1u) fail = 9;
        else if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowTeamOffset) != kCanonicalTeam) fail = 9;
        else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowTeamOffset) != 1u) fail = 9;
    }

    // With an out-of-range occupied row and third countable row, normalize the
    // occupied team to 0 and set the placeholder and third row teams to 1.
    if (!fail) {
        g_rowFixCase = 8u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, kUnset);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
        SetRow(&g_testTable, 2, 2, kUnset, kUnset, kUnset);      // a countable spare, bad team
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 3u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlOk) fail = 10;
        else if (s.spareOffRange != 1u) fail = 10;
        else if (s.teamClamped != 1u) fail = 10;                 // ... and the clamp took it
        else if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowTeamOffset) != kCanonicalTeam) fail = 10;
        else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowKindOffset) != kKindSpare) fail = 10;
        else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowTeamOffset) != 1u) fail = 10;
        else if (*(unsigned*)(g_testTable.rows + 2 * kRowStride + kRowTeamOffset) != kClampedTeam) fail = 10;
        else {
            unsigned offs[64];
            const unsigned n = TableDiffOffsets(&g_testTable, offs, 64);
            const unsigned relOcc = kTestCanary + 0u * kRowStride;
            const unsigned relPh  = kTestCanary + 1u * kRowStride;
            const unsigned relSp  = kTestCanary + 2u * kRowStride;
            bool inOccTeam = false, inPhKind = false, inPhTeam = false, inSpTeam = false, outside = false;
            unsigned raceRows = 0;
            for (unsigned k = 0; k < n; ++k) {
                const unsigned o = offs[k];
                if (o >= relOcc + kRowTeamOffset && o < relOcc + kRowTeamOffset + 4u) inOccTeam = true;
                else if (o >= relPh + kRowKindOffset && o < relPh + kRowKindOffset + 4u) inPhKind = true;
                else if (o >= relPh + kRowTeamOffset && o < relPh + kRowTeamOffset + 4u) inPhTeam = true;
                else if (o >= relSp + kRowTeamOffset && o < relSp + kRowTeamOffset + 4u) inSpTeam = true;
                else if (IsRowRaceOffset(o, 0u) || IsRowRaceOffset(o, 1u) || IsRowRaceOffset(o, 2u)) ++raceRows;
                else outside = true;
            }
            if (n == 0u || n > 24u || outside || !inOccTeam || !inPhKind || !inPhTeam || !inSpTeam ||
                raceRows > 4u) fail = 10;
            else if (FirstOutOfRangeTeam(&g_testTable, 3u) != 3u) fail = 10;   // the POST-CONDITION
        }
    }

    // ---- 9. the SAME spare row with a team INSIDE the counted pair is not a refusal:
    //         it passes the engine's own bound and the contiguous-teams step, so the
    //         normalisation still applies (this is the negative-of-the-negative).
    if (!fail) {
        g_rowFixCase = 9u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, kUnset);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
        SetRow(&g_testTable, 2, 2, kUnset, kUnset, 1u);          // a countable spare on team 1
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 3u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlOk) fail = 11;
        else if (s.spareOffRange != 0u || s.normalizeOccupied != 1u) fail = 11;
        else if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowTeamOffset) != kCanonicalTeam) fail = 11;
    }

    // ---- 10. THE WIDENED ARGUMENT: the second population pass (argument 1) now ACTS,
    //          with the same guards - here on the normalisation path.
    if (!fail) {
        g_rowFixCase = 10u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, kUnset);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
        TableSnapshot();
        BuildTestFrame(&frame, kDispatcherArg, begin, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlOk) fail = 12;
        else if (s.normalizeOccupied != 1u || s.team != 1u) fail = 12;
        else if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowKindOffset) != kKindSpare) fail = 12;
    }

    // The host-start pass alone creates authority. One successful dispatcher
    // pass may carry that same generation once; it cannot arm by itself, carry
    // a stale generation, or preserve authority after a refused/incomplete pass.
    if (!fail) {
        const SoloOpenPlaceholderSuppressionState hostStart =
            NextSoloOpenPlaceholderSuppression(0u, false, kHostStartArg,
                                               true, kSlOk, true, 19u);
        const SoloOpenPlaceholderSuppressionState pairedDispatcher =
            NextSoloOpenPlaceholderSuppression(hostStart.generation,
                                               hostStart.dispatcherCarryAvailable,
                                               kDispatcherArg, true, kSlOk, true, 19u);
        const SoloOpenPlaceholderSuppressionState extraDispatcher =
            NextSoloOpenPlaceholderSuppression(pairedDispatcher.generation,
                                               pairedDispatcher.dispatcherCarryAvailable,
                                               kDispatcherArg, true, kSlOk, true, 19u);
        const SoloOpenPlaceholderSuppressionState dispatcherAlone =
            NextSoloOpenPlaceholderSuppression(0u, false, kDispatcherArg,
                                               true, kSlOk, true, 19u);
        const SoloOpenPlaceholderSuppressionState staleDispatcher =
            NextSoloOpenPlaceholderSuppression(18u, true, kDispatcherArg,
                                               true, kSlOk, true, 19u);
        const SoloOpenPlaceholderSuppressionState refusedDispatcher =
            NextSoloOpenPlaceholderSuppression(19u, true, kDispatcherArg,
                                               true, kSlRefuseNoPlaceholder, true, 19u);
        const SoloOpenPlaceholderSuppressionState missingPlaceholder =
            NextSoloOpenPlaceholderSuppression(19u, true, kDispatcherArg,
                                               true, kSlOk, false, 19u);
        const SoloOpenPlaceholderSuppressionState nonSoloDispatcher =
            NextSoloOpenPlaceholderSuppression(19u, true, kDispatcherArg,
                                               false, kSlOk, true, 19u);
        const SoloOpenPlaceholderSuppressionState unfrozenHost =
            NextSoloOpenPlaceholderSuppression(0u, false, kHostStartArg,
                                               false, kSlOk, true, 19u);
        const SoloOpenPlaceholderSuppressionState missingHostPlaceholder =
            NextSoloOpenPlaceholderSuppression(0u, false, kHostStartArg,
                                               true, kSlOk, false, 19u);
        if (hostStart.generation != 19u || !hostStart.dispatcherCarryAvailable ||
            pairedDispatcher.generation != 19u || pairedDispatcher.dispatcherCarryAvailable ||
            extraDispatcher.generation != 0u || dispatcherAlone.generation != 0u ||
            staleDispatcher.generation != 0u || refusedDispatcher.generation != 0u ||
            missingPlaceholder.generation != 0u || nonSoloDispatcher.generation != 0u ||
            unfrozenHost.generation != 0u || missingHostPlaceholder.generation != 0u) fail = 25;
    }

    // ---- 11. any OTHER argument still refuses, and writes nothing
    if (!fail) {
        g_rowFixCase = 11u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, 0u);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
        TableSnapshot();
        BuildTestFrame(&frame, 2u, begin, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseArgUnsupported) fail = 13;
        else if (TableTouched(&g_testTable) != 0) fail = 13;
    }

    // ---- 12. count 0 and count > kMaxRows -> count_range, nothing written
    if (!fail) {
        g_rowFixCase = 12u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x77u, 0u, 0u);
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 0u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseCountRange) fail = 14;
        else {
            BuildTestFrame(&frame, kHostStartArg, begin, kMaxRows + 1u, 0);
            if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseCountRange) fail = 14;
            else if (TableTouched(&g_testTable) != 0) fail = 14;
        }
    }

    // ---- 13. a null table begin -> table_null, nothing written
    if (!fail) {
        g_rowFixCase = 13u;
        BuildTestTable(&g_testTable);
        BuildTestFrame(&frame, kHostStartArg, 0u, 2u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseTableNull) fail = 15;
        else if (TableTouched(&g_testTable) != 0) fail = 15;
    }

    // ---- 14. a provably unreadable span -> table_unreadable, nothing written. A page
    //          is allocated and released so the probe address is really decommitted,
    //          and the module's own page test confirms it before the case is used.
    if (!fail) {
        g_rowFixCase = 14u;
        BuildTestTable(&g_testTable);
        void* probe = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        unsigned probeVa = (unsigned)(ULONG_PTR)probe;
        if (probe) VirtualFree(probe, 0, MEM_RELEASE);
        if (!probe || PageCovers(probeVa, kRowStride)) {
            fail = 16;                       // no provably unreadable probe available
        } else {
            BuildTestFrame(&frame, kHostStartArg, probeVa, 1u, 0);
            SlScan s;
            if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseTableUnreadable) fail = 16;
        }
    }

    // ---- 15. a readable but NOT writable span -> table_unwritable, nothing written
    //          (and no fault: the module checks before it stores)
    if (!fail) {
        void* ro = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!ro) {
            fail = 17;
        } else {
            const unsigned roVa = (unsigned)(ULONG_PTR)ro;
            for (unsigned i = 0; i < 0x1000; ++i) ((unsigned char*)ro)[i] = kRowPattern;
            DWORD oldProtect = 0;
            if (!VirtualProtect(ro, 0x1000, PAGE_READONLY, &oldProtect)) {
                fail = 17;
            } else {
                g_rowFixCase = 15u;
                BuildTestFrame(&frame, kHostStartArg, roVa, 1u, 0);
                SlScan s;
                if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlRefuseTableUnwritable) fail = 17;
                else if (((const unsigned char*)ro)[kRowTeamOffset] != kRowPattern) fail = 17;
            }
            VirtualFree(ro, 0, MEM_RELEASE);
        }
    }

    // ---- 18. THE CLAMP IS INERT ON AN ALREADY-LEGAL TABLE. Every row's team is already
    //          inside {0,1} (occupied 0, the placeholder 1, a third countable row 1), so
    //          the clamp's rule must write NOT ONE BYTE: every team dword in the whole
    //          table - canaries and all - must still be the engine's own, and the only
    //          difference the handler may leave is the placeholder's kind dword, which is
    //          the module's PRE-EXISTING designed store (kind 0 -> 2) and not a team.
    if (!fail) {
        g_rowFixCase = 18u;
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x9C4132u, 0u, 0u);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 1u);
        SetRow(&g_testTable, 2, 2, kUnset, kUnset, 1u);
        TableSnapshot();
        BuildTestFrame(&frame, kHostStartArg, begin, 3u, 0);
        SlScan s;
        if (RunFixUp((const unsigned long*)FrameBlockFrame(&frame), &s) != kSlOk) fail = 23;
        else if (s.teamClamped != 0u) fail = 23;
        else if (s.team != 1u || s.normalizeOccupied != 0u) fail = 23;
        else if (FirstOutOfRangeTeam(&g_testTable, 3u) != 3u) fail = 23;   // already legal: stays legal
        else {
            // no TEAM byte anywhere in the table moved
            for (unsigned i = 0; i < kTestRows; ++i) {
                const unsigned char* row = g_testTable.rows + i * kRowStride;
                const unsigned char* ref = g_testTablePristine.rows + i * kRowStride;
                for (unsigned b = 0; b < 4u; ++b) {
                    if (row[kRowTeamOffset + b] != ref[kRowTeamOffset + b]) fail = 23;
                }
            }
            // ... and the ONLY differing bytes are inside the placeholder's kind dword
            unsigned offs[64];
            const unsigned n = TableDiffOffsets(&g_testTable, offs, 64);
            const unsigned relPh = kTestCanary + 1u * kRowStride;
            bool inPhKind = false, outside = false;
            for (unsigned k = 0; k < n; ++k) {
                const unsigned o = offs[k];
                if (o >= relPh + kRowKindOffset && o < relPh + kRowKindOffset + 4u) inPhKind = true;
                else outside = true;
            }
            if (!fail && (n == 0u || n > 4u || outside || !inPhKind)) fail = 23;
        }
    }

    // ---- 20. a frame whose TABLE SLOTS are unreadable -> count_unreadable, nothing written.
    //          Two committed pages are taken and the FIRST is decommitted, so the frame pointer
    //          sits in the second page while [frame-0x1E8]/[frame-0x1E0] fall in the free one.
    //          The guard is the one that had no case of its own; it is driven here so that
    //          "every guard, by name, writing nothing" is a measured claim and not a list.
    if (!fail) {
        g_rowFixCase = 20u;
        void* two = VirtualAlloc(0, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!two) {
            fail = 24;
        } else {
            const unsigned base = (unsigned)(ULONG_PTR)two;
            const unsigned frameVa = base + 0x1000u + 0x100u;
            *(unsigned*)(base + 0x1000u + 0x100u + kFrameArgOffset) = kHostStartArg;
            VirtualFree(two, 0x1000, MEM_DECOMMIT);            // the first page goes away
            BuildTestTable(&g_testTable);
            TableSnapshot();
            if (PageCovers(frameVa - kFrameTableBeginOffset, 4u) ||
                PageCovers(frameVa - kFrameTableCountOffset, 4u)) {
                fail = 24;                                     // no provably unreadable probe
            } else {
                SlScan s;
                if (RunFixUp((const unsigned long*)frameVa, &s) != kSlRefuseCountUnreadable) fail = 24;
                else if (s.arg != kHostStartArg) fail = 24;     // the argument WAS readable
                else if (TableTouched(&g_testTable) != 0u) fail = 24;
            }
            VirtualFree(two, 0, MEM_RELEASE);
        }
    }

    // ---- 16. a null frame -> no_frame, and the frame the handler was given must be
    //          byte-for-byte untouched by every case above (canary 0xCD everywhere).
    if (!fail) {
        SlScan s;
        g_rowFixCase = 16u;
        if (RunFixUp(0, &s) != kSlRefuseNoFrame) fail = 18;
    }

    // ---- 17. the guard names are the ones the log prints. There are NINE of them: the
    //          tenth, `occupied_team_unsupported`, is the guard this change REMOVED (its
    //          state is now fixed by the clamp), so it is no longer in the mapping.
    if (!fail) {
        if (lstrcmpA(CodeName(kSlRefuseNoFrame), "no_frame") != 0 ||
            lstrcmpA(CodeName(kSlRefuseArgUnsupported), "arg_unsupported") != 0 ||
            lstrcmpA(CodeName(kSlRefuseCountUnreadable), "count_unreadable") != 0 ||
            lstrcmpA(CodeName(kSlRefuseCountRange), "count_range") != 0 ||
            lstrcmpA(CodeName(kSlRefuseTableNull), "table_null") != 0 ||
            lstrcmpA(CodeName(kSlRefuseTableUnreadable), "table_unreadable") != 0 ||
            lstrcmpA(CodeName(kSlRefuseTableUnwritable), "table_unwritable") != 0 ||
            lstrcmpA(CodeName(kSlRefuseNoPlaceholder), "no_placeholder") != 0 ||
            lstrcmpA(CodeName(kSlRefuseOccupiedNotOne), "occupied_not_one") != 0 ||
            lstrcmpA(CodeName(kSlOk), "ok") != 0) fail = 19;
    }

    // ---- 14. the constants are the engine's own numbers
    if (!fail) {
        if (kRowStride != 0xC8u) fail = 20;
        else if (kRowKindOffset != 0x00u || kRowTeamOffset != 0x68u) fail = 20;
        else if (kRowUidLoOffset != 0x08u || kRowUidHiOffset != 0x0Cu) fail = 20;
        else if (kFrameTableBeginOffset != 0x1E8u || kFrameTableCountOffset != 0x1E0u) fail = 20;
        else if (kFrameArgOffset != 8u) fail = 20;
        else if (kMaxRows < 3u || kMaxRows > 8u) fail = 20;
        else if (kHostStartArg != 0u || kDispatcherArg != 1u) fail = 20;
        else if (kMaxOccupiedTeam != 1u || kCanonicalTeam != 0u) fail = 20;
        else if (kClampedTeam != 1u) fail = 20;
        else if (kFrameHistOffset != 0x3Cu || kFrameBoundOffset != 0x40u) fail = 20;
        else if (kKindSpare != 2u || kKindPlaceholder != 0u) fail = 20;
        else if (kUnset != 0xFFFFFFFFu) fail = 20;
    }

    // The handler must preserve the complete test-frame image. The sticky count
    // also detects writes before a later frame rebuild; a byte count alone is
    // insufficient because stored dwords can contain the fill byte.
    if (!fail) {
        unsigned n = 0;
        for (unsigned i = 0; i < sizeof(frame.b); ++i) if (frame.b[i] != 0xCD) ++n;
        g_frameNonCd = n;
        // The frame may differ only in the declared race dwords, with each value
        // matching its write record.
        unsigned stray = 0;
        for (unsigned i = 0; i < sizeof(frame.b); ++i) {
            if (frame.b[i] == g_frameRef.b[i]) continue;
            if (IsDeclaredFrameWrite(&frame, i)) continue;
            ++stray;
        }
        if (stray != 0u || g_frameStray != 0u) fail = 21;
    }

    // ---- 15b. THE NEGATIVE CONTROL for the check above: it must CATCH a write. One byte
    //           of the block - a byte the test never stored - is changed behind the check's
    //           back, the check must report exactly that byte and its offset, and the block
    //           is restored afterwards. Without this, a detector that silently stopped
    //           working would turn the check above into a green line that proves nothing.
    if (!fail) {
        const unsigned probeOff = kTestBlockFrameOff + 0x40u;      // never stored by the test
        const unsigned char saved = frame.b[probeOff];
        unsigned offs[2] = { 0xFFFFFFFFu, 0xFFFFFFFFu };
        frame.b[probeOff] = (unsigned char)(saved ^ 0x5Au);
        if (FrameStrayBytes(&frame) != 1u) fail = 22;
        else if (FrameStrayOffsets(&frame, offs, 2u) != 1u || offs[0] != probeOff) fail = 22;
        frame.b[probeOff] = saved;                                 // put it back
        if (!fail && FrameStrayBytes(&frame) != 0u) fail = 22;
    }

    // ---- 19. Exercise loop-bound arithmetic on a separate synthetic frame;
    // verify invalid, corrected and already-valid tables independently.
    if (!fail) {
        unsigned d = 0;
        if (!RowLoopBoundCheck(&d)) fail = 30u + d;
    }

    if (fail) {
        // Keep the diagnostic legend within its bounded line buffer.
        Log("ROWFIXSELFTEST detail=%u (1 act, 2 wrote outside the designed dwords, 3 read field "
            "touched, 4 team complement, 5 two occupied, 6 zero occupied, 7 no placeholder, "
            "8 normalisation, 9 normalisation(team 5), 10 the removed refusal's state not fixed, "
            "11 a legal spare refused, 12 arg-1 did not act, 13 a bad arg acted, 14 count range, "
            "15 null table, 16 unreadable span, 17 read-only span, 18 null frame, 19 guard name, "
            "20 constant, 21 frame written, 22 frame check blind, 23 clamp not inert on a legal "
            "table, 24 count slots unreadable not refused, 31 the loop model misses the defect, "
            "32 not fixed, 33 a row kept a team, "
            "34 wrote outside the designed dwords, 35 bound != count, 36 legal table moved) "
            "touched=%u fixes=%u refused=%u normalized=%u clamped=%u",
            fail, TableTouched(&g_testTable), g_fixes, g_refused, g_teamNormalized, g_teamClamped);
        // The frame verdict, named by OFFSET and by sub-case: `written` is measured
        // against the image BuildTestFrame wrote, `earlier` is the sticky count taken
        // between two builds (with the sub-case that ran when it was taken), `noncd` is
        // the old fill-count diagnostic, and the three slot values are printed so a
        // collision of a stored byte with the 0xCD fill value is visible at a glance.
        if (fail == 21u) {
            unsigned offs[4] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            const unsigned wrote = FrameStrayOffsets(&frame, offs, 4u);
            Log("ROWFIXSELFTEST_FRAME case=%u written=%u off=%03X,%03X earlier=%u earlier_case=%u "
                "at=%03X noncd=%u arg=%08X begin=%08X count=%08X",
                g_rowFixCase, wrote, offs[0], offs[1], g_frameStray, g_frameStrayCase,
                g_frameStrayOff, g_frameNonCd,
                *(const unsigned*)(frame.b + kTestBlockFrameOff + kFrameArgOffset),
                *(const unsigned*)(frame.b + kTestBlockFrameOff - kFrameTableBeginOffset),
                *(const unsigned*)(frame.b + kTestBlockFrameOff - kFrameTableCountOffset));
        }
    } else {
        Log("ROWFIXSELFTEST ok: the FIRST kind-0/uid=-1:-1 row became kind 2 (only the designed "
            "dwords moved, uid pair/sub-container/ordinal/flag byte untouched); an out-of-range "
            "occupied team (-1 and 5) was NORMALISED to 0 with the placeholder taking 1; the TEAM "
            "CLAMP put every OTHER out-of-range row into {0,1} (the third countable row of the "
            "removed refusal's fixture included) and wrote NOTHING on a legal table; the builder's "
            "own loop arithmetic read bound = count + 3 on the unfixed table and bound == "
            "count after the handler; two occupied rows, zero occupied rows, no placeholder, a bad "
            "argument, count 0 and count>%u, a null table, an unreadable span, a read-only span "
            "and a null frame all refused by name and wrote nothing; the argument-1 pass ACTS",
            kMaxRows);
    }
    g_frameWatch = false;      // the sticky watch is this check's, not the whole module's
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 12b. the SECOND site's check: the REAL handler, a synthetic GameInfo and a
//      synthetic option vector, every guard by name, and a whole-image diff
// ===========================================================================
// The handler's provenance guard compares the pointer its caller passed with the root the
// stub read from the engine's manager global. The check therefore drives the handler with
// the SAME two values the stub would pass - the synthetic root and the pointer built from
// it - so the guard is exercised unmodified and no host address has to be rearranged: the
// stub's own read of 0x01335A78 is proved separately, from the emitted bytes (the operand
// decode in SelfTest and the static verifier) and by the executed-stub check.
const unsigned kMatyTestPairs  = kOptionCountMax;
const unsigned kMatyTestCanary = 0x40u;

struct MatyGiBlock {
    unsigned char b[kGameInfoOffset + kOptionCapOffset + 4u + 0x20u];
};
struct MatyVecBlock {
    unsigned char before[kMatyTestCanary];
    unsigned char pairs[kMatyTestPairs * kOptionStride];
    unsigned char after[kMatyTestCanary];
};
struct MatyImage {
    MatyGiBlock gi;      // the synthetic GameInfo (its first byte IS the root)
    MatyVecBlock vec;    // the synthetic option vector's storage, canaries included
};
MatyImage g_maty;                 // .bss: no stack pressure
MatyImage g_matyPristine;         // the image the check last built

unsigned MatyRootVa() { return (unsigned)(ULONG_PTR)g_maty.gi.b; }
unsigned MatyGiVa()   { return MatyRootVa() + kGameInfoOffset; }
unsigned MatyVecVa()  { return (unsigned)(ULONG_PTR)g_maty.vec.pairs; }
unsigned MatyRel(const void* p) {
    return (unsigned)((const unsigned char*)p - (const unsigned char*)&g_maty);
}
unsigned MatyEnd() { return *(const unsigned*)(MatyGiVa() + kOptionEndOffset); }
void SetMatyEnd(unsigned end) { *(unsigned*)(MatyGiVa() + kOptionEndOffset) = end; }
void SetMatyBegin(unsigned begin) { *(unsigned*)(MatyGiVa() + kOptionVecOffset) = begin; }
void SetMatyPair(unsigned i, unsigned id, unsigned value) {
    unsigned char* p = g_maty.vec.pairs + i * kOptionStride;
    *(unsigned*)p = id;
    *(unsigned*)(p + 4u) = value;
}

// The image build. Both blocks are filled with a byte the handler must not write, the
// header names the synthetic storage, and every pair starts as a legal registry id so a
// case has to arrange only what it is about.
void BuildMatyImage(unsigned count) {
    unsigned char* g = (unsigned char*)&g_maty;
    for (unsigned i = 0; i < sizeof(g_maty); ++i) g[i] = 0xCD;
    SetMatyBegin(MatyVecVa());
    SetMatyEnd(MatyVecVa() + count * kOptionStride);
    *(unsigned*)(MatyGiVa() + kOptionCapOffset) = kMatyTestPairs;
    for (unsigned i = 0; i < kMatyTestPairs; ++i) SetMatyPair(i, 0x41494446u, 0u);   // AIDF=0
}
void MatySnapshot() { g_matyPristine = g_maty; }

// How many bytes of the WHOLE image - the GameInfo and the vector storage, canaries
// included - differ from the image the check last built.
unsigned MatyTouched() {
    const unsigned char* a = (const unsigned char*)&g_maty;
    const unsigned char* b = (const unsigned char*)&g_matyPristine;
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(g_maty); ++i) if (a[i] != b[i]) ++n;
    return n;
}
unsigned MatyDiffOffsets(unsigned* out, unsigned cap) {
    const unsigned char* a = (const unsigned char*)&g_maty;
    const unsigned char* b = (const unsigned char*)&g_matyPristine;
    unsigned n = 0;
    for (unsigned i = 0; i < sizeof(g_maty); ++i) {
        if (a[i] != b[i]) {
            if (n < cap) out[n] = i;
            ++n;
        }
    }
    return n;
}

// One refusal case: the real handler body, the required guard code, and a whole-image diff
// of ZERO - the property every refusal in this module has to keep. The root is passed
// explicitly, exactly as the stub would pass it.
int MatyRefusalCase(unsigned gi, unsigned root, int wantCode, unsigned* seenCount) {
    MatyScan s;
    const int code = RunMatyFix(gi, root, &s);
    if (seenCount) *seenCount = s.count;
    if (code != wantCode) return 0;
    return MatyTouched() == 0u ? 1 : 0;
}

// THE CHECK. Every acting case asserts the designed bytes and NOTHING else (diffed against
// the image the check built, canaries included); every refusing case asserts its guard BY
// NAME and that not one byte moved; and the detach-time rollback is proved to restore the
// image byte for byte.
int MatyFixSelfTest(unsigned* detail) {
    *detail = 0;
    unsigned fail = 0;

    // ---- 1. MATY LAST: the end word is the ONLY dword that moves -------------------
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(0, 0x5650544Bu, 1u);      // VPTK
        SetMatyPair(1, 0x534C4F43u, 1u);      // SLOC
        SetMatyPair(2, kMatyId, 1u);          // MATY, LAST
        MatySnapshot();
        const unsigned endBefore = MatyEnd();
        MatyScan s;
        const int code = RunMatyFix(MatyGiVa(), MatyRootVa(), &s);
        if (code != kMatyOk) fail = 41;
        else if (s.count != 3u || s.found != 2u || s.dups != 1u || s.moved != 0u) fail = 41;
        else if (s.endAfter != endBefore - kOptionStride) fail = 41;
        else if (MatyEnd() != endBefore - kOptionStride) fail = 41;
        else {
            unsigned offs[64];
            const unsigned nd = MatyDiffOffsets(offs, 64);
            const unsigned lo = MatyRel((const void*)(MatyGiVa() + kOptionEndOffset));
            bool inEnd = false, outside = false;
            for (unsigned k = 0; k < nd; ++k) {
                if (offs[k] >= lo && offs[k] < lo + 4u) inEnd = true;
                else outside = true;
            }
            // exactly one dword: at least one of its bytes moved, no byte outside it did
            if (nd == 0u || nd > 4u || outside || !inEnd) fail = 41;
            // ... and the vector's own storage is untouched: the dropped element keeps its
            // bytes, it simply left the live range
            if (!fail && *(const unsigned*)(g_maty.vec.pairs + 2 * kOptionStride) != kMatyId) fail = 41;
        }
    }

    // ---- 2. MATY MID-LIST: the last pair is moved over it, then the end drops by 8 ----
    if (!fail) {
        BuildMatyImage(4u);
        SetMatyPair(0, 0x5650544Bu, 1u);      // VPTK
        SetMatyPair(1, kMatyId, 1u);          // MATY, in the middle
        SetMatyPair(2, 0x52535354u, 1u);      // RSST
        SetMatyPair(3, 0x41494446u, 2u);      // AIDF = 2  (the last pair)
        MatySnapshot();
        const unsigned endBefore = MatyEnd();
        MatyScan s;
        const int code = RunMatyFix(MatyGiVa(), MatyRootVa(), &s);
        if (code != kMatyOk) fail = 42;
        else if (s.count != 4u || s.found != 1u || s.moved != 1u || s.matyValue != 1u) fail = 42;
        else if (MatyEnd() != endBefore - kOptionStride) fail = 42;
        else if (*(const unsigned*)(g_maty.vec.pairs + 1 * kOptionStride) != 0x41494446u ||
                 *(const unsigned*)(g_maty.vec.pairs + 1 * kOptionStride + 4u) != 2u) fail = 42;
        else {
            // The live range afterwards holds every input pair except MATY, each with its own
            // value - and the pair the swap displaced is the LAST one, which is why the
            // sequence is `input[0..found-1], input[count-1], input[found+1..count-2]`:
            // a swap cannot preserve the position of the pairs after the hole without
            // rewriting them, and rewriting them is exactly what this module must not do.
            const unsigned wantIds[3] = { 0x5650544Bu, 0x41494446u, 0x52535354u };
            const unsigned wantVal[3] = { 1u, 2u, 1u };
            for (unsigned i = 0; i < 3u && !fail; ++i) {
                if (*(const unsigned*)(g_maty.vec.pairs + i * kOptionStride) != wantIds[i] ||
                    *(const unsigned*)(g_maty.vec.pairs + i * kOptionStride + 4u) != wantVal[i]) fail = 42;
            }
            // ... and NOT ONE MATY pair is left inside the live range: that is the property
            // the validator needs, and it is what makes the removal complete.
            for (unsigned i = 0; i < 3u && !fail; ++i) {
                if (*(const unsigned*)(g_maty.vec.pairs + i * kOptionStride) == kMatyId) fail = 42;
            }
            // the pair the move displaced keeps its own bytes: the module wrote the last
            // pair over the MATY slot and nothing else
            if (!fail && *(const unsigned*)(g_maty.vec.pairs + 3 * kOptionStride) != 0x41494446u)
                fail = 42;
            if (!fail) {
                unsigned offs[64];
                const unsigned nd = MatyDiffOffsets(offs, 64);
                const unsigned loSlot = MatyRel((const void*)(g_maty.vec.pairs + 1 * kOptionStride));
                const unsigned loEnd = MatyRel((const void*)(MatyGiVa() + kOptionEndOffset));
                bool inSlot = false, inEnd = false, outside = false;
                for (unsigned k = 0; k < nd; ++k) {
                    const unsigned o = offs[k];
                    if (o >= loSlot && o < loSlot + kOptionStride) inSlot = true;
                    else if (o >= loEnd && o < loEnd + 4u) inEnd = true;
                    else outside = true;
                }
                if (nd == 0u || nd > 12u || outside || !inSlot || !inEnd) fail = 42;
            }
        }
    }

    // ---- 3. NO MATY: the vanilla three-player shape. NOT ONE BYTE may be written. ----
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(0, 0x5650544Bu, 1u);
        SetMatyPair(1, 0x534C4F43u, 1u);
        SetMatyPair(2, 0x52535354u, 1u);
        MatySnapshot();
        MatyScan s;
        const int code = RunMatyFix(MatyGiVa(), MatyRootVa(), &s);
        if (code != kMatyNone) fail = 43;
        else if (s.count != 3u || s.dups != 0u || s.found != kMatyNoIndex) fail = 43;
        else if (MatyTouched() != 0u) fail = 43;          // THE WHOLE-IMAGE DIFF
        else if (MatyEnd() != MatyVecVa() + 3u * kOptionStride) fail = 43;
    }

    // ---- 4. ENTERED TWICE: the second entry finds no MATY pair and writes nothing ----
    if (!fail) {
        BuildMatyImage(4u);
        SetMatyPair(0, 0x5650544Bu, 1u);
        SetMatyPair(1, kMatyId, 1u);
        SetMatyPair(2, 0x52535354u, 1u);
        SetMatyPair(3, 0x41494446u, 2u);
        MatySnapshot();
        const int first = SlMatyHandler(MatyGiVa(), MatyRootVa());   // the EXPORTED handler
        if (first != 1) fail = 44;
        else {
            MatySnapshot();                              // the repaired image is the reference
            const int second = SlMatyHandler(MatyGiVa(), MatyRootVa());
            if (second != 0) fail = 44;
            else if (MatyTouched() != 0u) fail = 44;     // idempotent: no byte moved
            else if (MatyEnd() != MatyVecVa() + 3u * kOptionStride) fail = 44;
        }
    }

    // ---- 5. THE GUARDS, each by name, each writing nothing ---------------------------
    // (a) the pointer the stub pushed is null
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(2, kMatyId, 1u);
        MatySnapshot();
        if (!MatyRefusalCase(0u, MatyRootVa(), kMatyRefuseNoGi, 0)) fail = 45;
    }
    // (b) the root the stub read is NULL: `gi != 0 + 0x118`, so the provenance guard refuses
    //     rather than treating a null root as a GameInfo at 0x118
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(2, kMatyId, 1u);
        MatySnapshot();
        const int code = RunMatyFix(MatyGiVa(), 0u, 0);
        if (code != kMatyRefuseGiMismatch) fail = 46;
        else if (MatyTouched() != 0u) fail = 46;
    }
    // (c) the pointer is not the GameInfo the global names
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(2, kMatyId, 1u);
        MatySnapshot();
        if (!MatyRefusalCase(MatyGiVa() + 8u, MatyRootVa(), kMatyRefuseGiMismatch, 0)) fail = 47;
    }
    // (d)+(e) the header is not readable, and is readable but not writable. Both need a
    // pointer whose +0x118 IS the provenance answer while its +0xD60 lands elsewhere: the
    // root is placed 0x400 into a two-page region, so the header falls in the second page.
    if (!fail) {
        void* two = VirtualAlloc(0, 0x2000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!two) fail = 48;
        else {
            const unsigned base = (unsigned)(ULONG_PTR)two;
            const unsigned root = base + 0x400u;
            const unsigned gi = root + kGameInfoOffset;          // base + 0x518
            const unsigned header = gi + kOptionVecOffset;       // base + 0x1278 (page 2)
            VirtualFree((void*)(base + 0x1000u), 0x1000, MEM_DECOMMIT);
            BuildMatyImage(1u);                                  // fills + snapshots the normal image
            SetMatyPair(0, kMatyId, 1u);
            MatySnapshot();
            if (PageCovers(header, kOptionHeaderSize)) {
                fail = 48;                                       // the probe is not unreadable
            } else if (!MatyRefusalCase(gi, root, kMatyRefuseHeaderUnreadable, 0)) {
                fail = 48;
            } else {
                // ... and the same header, readable but READ-ONLY
                DWORD oldProtect = 0;
                void* page2 = VirtualAlloc((void*)(base + 0x1000u), 0x1000, MEM_COMMIT, PAGE_READWRITE);
                if (!page2 || !VirtualProtect(page2, 0x1000, PAGE_READONLY, &oldProtect)) {
                    fail = 49;
                } else {
                    if (!PageCovers(header, kOptionHeaderSize) || PageWritable(header, kOptionHeaderSize)) {
                        fail = 49;                               // the probe is not read-only
                    } else if (!MatyRefusalCase(gi, root, kMatyRefuseHeaderUnwritable, 0)) {
                        fail = 49;
                    }
                }
            }
            VirtualFree(two, 0, MEM_RELEASE);
        }
    }
    // (f) begin == 0
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(2, kMatyId, 1u);
        SetMatyBegin(0u);
        MatySnapshot();
        if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseTableNull, 0)) fail = 50;
    }
    // (g) end < begin
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(2, kMatyId, 1u);
        SetMatyEnd(MatyVecVa() - kOptionStride);
        MatySnapshot();
        if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseTableOrder, 0)) fail = 51;
    }
    // (h) (end - begin) is not a whole number of pairs
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(2, kMatyId, 1u);
        SetMatyEnd(MatyVecVa() + 7u);
        MatySnapshot();
        if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseTableStride, 0)) fail = 52;
    }
    // (i) count 0 and count > 64
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(2, kMatyId, 1u);
        SetMatyEnd(MatyVecVa());
        MatySnapshot();
        if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseCountRange, 0)) fail = 53;
        else {
            BuildMatyImage(3u);
            SetMatyPair(2, kMatyId, 1u);
            SetMatyEnd(MatyVecVa() + (kOptionCountMax + 1u) * kOptionStride);
            MatySnapshot();
            if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseCountRange, 0)) fail = 53;
        }
    }
    // (j) a provably unreadable span
    if (!fail) {
        void* probe = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        const unsigned probeVa = (unsigned)(ULONG_PTR)probe;
        if (probe) VirtualFree(probe, 0, MEM_RELEASE);
        if (!probe || PageCovers(probeVa, kOptionStride * 2u)) {
            fail = 54;
        } else {
            BuildMatyImage(2u);
            SetMatyPair(1, kMatyId, 1u);
            SetMatyBegin(probeVa);
            SetMatyEnd(probeVa + kOptionStride * 2u);
            MatySnapshot();
            if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseTableUnreadable, 0)) fail = 54;
        }
    }
    // (k) a readable but NOT writable span
    if (!fail) {
        void* ro = VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!ro) {
            fail = 55;
        } else {
            const unsigned roVa = (unsigned)(ULONG_PTR)ro;
            for (unsigned i = 0; i < 0x1000; ++i) ((unsigned char*)ro)[i] = 0xCD;
            DWORD oldProtect = 0;
            if (!VirtualProtect(ro, 0x1000, PAGE_READONLY, &oldProtect)) {
                fail = 55;
            } else {
                BuildMatyImage(2u);
                SetMatyPair(1, kMatyId, 1u);
                SetMatyBegin(roVa);
                SetMatyEnd(roVa + kOptionStride * 2u);
                MatySnapshot();
                if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseTableUnwritable, 0)) fail = 55;
                else if (((const unsigned char*)ro)[0] != 0xCD) fail = 55;
            }
            VirtualFree(ro, 0, MEM_RELEASE);
        }
    }
    // (l) MORE THAN ONE MATY pair: a state this module refuses to half-fix
    if (!fail) {
        BuildMatyImage(3u);
        SetMatyPair(0, kMatyId, 1u);
        SetMatyPair(1, 0x5650544Bu, 1u);
        SetMatyPair(2, kMatyId, 1u);
        MatySnapshot();
        unsigned seen = 0;
        if (!MatyRefusalCase(MatyGiVa(), MatyRootVa(), kMatyRefuseDuplicate, &seen)) fail = 56;
        else if (seen != 3u) fail = 56;
    }

    // ---- 6. the guard names are the ones the log prints ------------------------------
    if (!fail) {
        if (lstrcmpA(MatyCodeName(kMatyRefuseNoGi), "maty_no_gi") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseGiMismatch), "maty_gi_mismatch") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseHeaderUnreadable), "maty_header_unreadable") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseHeaderUnwritable), "maty_header_unwritable") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseTableNull), "maty_table_null") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseTableOrder), "maty_table_order") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseTableStride), "maty_table_stride") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseCountRange), "maty_count_range") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseTableUnreadable), "maty_table_unreadable") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseTableUnwritable), "maty_table_unwritable") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseDuplicate), "maty_duplicate") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseIdxRange), "maty_idx_range") != 0 ||
            lstrcmpA(MatyCodeName(kMatyRefuseEndReadback), "maty_end_readback") != 0 ||
            lstrcmpA(MatyCodeName(kMatyNone), "none") != 0 ||
            lstrcmpA(MatyCodeName(kMatyOk), "ok") != 0) fail = 57;
    }

    // ---- 7. the diagnostic the next run needs: the whole shape, and a MISSING engine id
    // ---- reported as a finding while the MATY removal still happens ------------------
    if (!fail) {
        char shape[kOptionCountMax * 16u + 1u];
        char missing[16];
        unsigned char pairs[3 * kOptionStride];
        *(unsigned*)(pairs + 0 * kOptionStride) = 0x5650544Bu;   // VPTK
        *(unsigned*)(pairs + 0 * kOptionStride + 4u) = 1u;
        *(unsigned*)(pairs + 1 * kOptionStride) = 0x534C4F43u;   // SLOC
        *(unsigned*)(pairs + 1 * kOptionStride + 4u) = 1u;
        *(unsigned*)(pairs + 2 * kOptionStride) = kMatyId;       // MATY
        *(unsigned*)(pairs + 2 * kOptionStride + 4u) = 1u;
        MatyShapeText(pairs, 3u, shape, sizeof(shape));
        if (lstrcmpA(shape, "VPTK=1 SLOC=1 MATY=1") != 0) fail = 58;
        else {
            const unsigned mask = MatyLsMask(pairs, 3u);
            if (mask != 0x3u) fail = 58;                         // RSST is missing
            else {
                MatyLsMissingText(mask, missing, sizeof(missing));
                if (lstrcmpA(missing, "RSST") != 0) fail = 58;
                else {
                    MatyLsMissingText(0x7u, missing, sizeof(missing));
                    if (lstrcmpA(missing, "-") != 0) fail = 58;
                }
            }
        }
        // ... and the repair still happens, with the missing id counted as a finding
        if (!fail) {
            const unsigned before = g_matyMissingLs;
            BuildMatyImage(3u);
            SetMatyPair(0, 0x5650544Bu, 1u);
            SetMatyPair(1, 0x534C4F43u, 1u);
            SetMatyPair(2, kMatyId, 1u);
            MatySnapshot();
            MatyScan s;
            if (RunMatyFix(MatyGiVa(), MatyRootVa(), &s) != kMatyOk) fail = 58;
            else if (s.lsMask != 0x3u) fail = 58;
            else if (g_matyMissingLs != before + 1u) fail = 58;
            else if (MatyEnd() != MatyVecVa() + 2u * kOptionStride) fail = 58;
        }
    }

    // ---- 8. THE ROLLBACK: the repair is put back, byte for byte ----------------------
    if (!fail) {
        BuildMatyImage(4u);
        SetMatyPair(0, 0x5650544Bu, 1u);
        SetMatyPair(1, kMatyId, 1u);
        SetMatyPair(2, 0x52535354u, 1u);
        SetMatyPair(3, 0x41494446u, 2u);
        MatySnapshot();
        MatyScan s;
        if (RunMatyFix(MatyGiVa(), MatyRootVa(), &s) != kMatyOk) fail = 59;
        else if (MatyTouched() == 0u) fail = 59;                 // the repair really happened
        else {
            const int undone = MatyRollback();
            if (undone != 3) fail = 59;                          // both the pair AND the end
            else if (MatyTouched() != 0u) fail = 59;             // the image is byte-identical
            else if (MatyEnd() != MatyVecVa() + 4u * kOptionStride) fail = 59;
            else if (*(const unsigned*)(g_maty.vec.pairs + 1 * kOptionStride) != kMatyId) fail = 59;
        }
    }
    // ---- 9. THE ROLLBACK'S NEGATIVE: a vector that is no longer ours is NOT touched ---
    if (!fail) {
        BuildMatyImage(4u);
        SetMatyPair(0, 0x5650544Bu, 1u);
        SetMatyPair(1, kMatyId, 1u);
        SetMatyPair(2, 0x52535354u, 1u);
        SetMatyPair(3, 0x41494446u, 2u);
        MatySnapshot();
        MatyScan s;
        if (RunMatyFix(MatyGiVa(), MatyRootVa(), &s) != kMatyOk) fail = 60;
        else {
            // the vector is no longer the one this module repaired (the engine replaced its
            // storage): the header no longer names the begin the record holds, so the
            // rollback must write NOTHING at all
            SetMatyBegin(MatyVecVa() + kOptionStride);
            MatySnapshot();
            const int undone = MatyRollback();
            if (undone != 0) fail = 60;
            else if (MatyTouched() != 0u) fail = 60;
        }
    }

    if (fail) {
        Log("MATYFIXSELFTEST detail=%u (41 MATY-last not one dword, "
            "42 MATY-mid not moved, 43 no-MATY wrote, 44 not idempotent, 45 no_gi, "
            "46 a null root was not refused, 47 gi_mismatch, 48 header_unreadable, "
            "49 header_unwritable, "
            "50 table_null, 51 table_order, 52 table_stride, 53 count_range, 54 table_unreadable, "
            "55 table_unwritable, 56 duplicate, 57 guard name, 58 shape/ls report, "
            "59 rollback did not restore, 60 rollback touched a vector that was not ours) "
            "touched=%u repairs=%u none=%u refused=%u",
            fail, MatyTouched(), g_matyRepairs, g_matyNone, g_matyRefused);
    } else {
        Log("MATYFIXSELFTEST ok: MATY last -> exactly the end dword; MATY mid -> the last pair "
            "moved over it plus the end dword, the remaining ids the input minus MATY; no MATY "
            "-> a whole-image diff of ZERO; a second entry -> no MATY and no write; all %u "
            "guards refused by name with the image byte-identical; the rollback restored the "
            "image byte for byte and wrote nothing when the vector was no longer ours",
            (unsigned)(kMatyRefuseEndReadback - kMatyRefuseNoGi + 1));
    }
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 13. the executed-stub self-test: the real bytes, on the real CPU
// ===========================================================================
// The strongest check this module can make without a game. One executable page holds
// three pieces of emitted code:
//
//   * the stub itself (a copy of the emitted bytes, with ONLY its rel32 field
//     retargeted to the landing pad - that field is the only byte that differs from
//     what would be installed);
//   * a THUNK that loads the sentinels into EAX/EBX/ECX/EDX/ESI/EDI, sets EBP to the
//     synthetic frame, sets the flags with a `cmp`, records the entry ESP and the
//     entry flags, calls the stub and returns;
//   * a PAD (the stub's resume target) that records the flags it was entered with and
//     every register, plus [EBP-0x14] (the replayed store), then `ret`s back into the
//     thunk.
//
// Why emitted code and not inline asm: the register set-up and the register check must
// not depend on the compiler's allocation choices, and this way the whole path is
// executed as a normal C call through a function pointer - which ALSO proves the stack
// is neutral, because the pad's `ret` and the thunk's `ret` have to land.
unsigned g_stubRegs[10];      // 0 EAX, 1 EBX, 2 ECX, 3 EDX, 4 ESI, 5 EDI, 6 EBP, 7 flags, 8 ESP, 9 [EBP-0x14]
unsigned g_stubEntry[2];      // 0 ESP at the thunk's call, 1 flags just before it
const unsigned kPadMarker = 0x51F70001u;

// mov [imm32], reg ;  (all of these write no flags)
void EmitStore(unsigned char* at, unsigned* slot, int regOpcode) {
    at[0] = 0x89;                         // mov [imm32], r32
    at[1] = (unsigned char)(0x05 | (regOpcode << 3));
    *(unsigned*)(at + 2) = (unsigned)(ULONG_PTR)slot;
}
// mov r32, imm32
void EmitMovImm(unsigned char* at, int regOpcode, unsigned imm) {
    at[0] = (unsigned char)(0xB8 + regOpcode);
    *(unsigned*)(at + 1) = imm;
}

// The pad: record the flags and every register, record [EBP-0x14] (the replay), return
// the marker in EAX. `pushfd; pop eax` is used because POP does not write flags, so the
// recorded value is the flags AT THE STUB'S EXIT - which is the whole point.
unsigned EmitPad(unsigned char* at) {
    unsigned n = 0;
    { EmitStore(at + n, &g_stubRegs[0], 0); n += 6; }  // mov [eax], eax   (record BEFORE pushfd)
    at[n++] = 0x9C;                                   // pushfd
    at[n++] = 0x58;                                   // pop eax
    { EmitStore(at + n, &g_stubRegs[7], 0); n += 6; }  // mov [flags], eax
    { EmitStore(at + n, &g_stubRegs[1], 3); n += 6; }  // mov [ebx], ebx
    { EmitStore(at + n, &g_stubRegs[2], 1); n += 6; }  // mov [ecx], ecx
    { EmitStore(at + n, &g_stubRegs[3], 2); n += 6; }  // mov [edx], edx
    { EmitStore(at + n, &g_stubRegs[4], 6); n += 6; }  // mov [esi], esi
    { EmitStore(at + n, &g_stubRegs[5], 7); n += 6; }  // mov [edi], edi
    { EmitStore(at + n, &g_stubRegs[6], 5); n += 6; }  // mov [ebp], ebp
    at[n++] = 0x89; at[n++] = 0xE8;                    // mov eax, ebp
    at[n++] = 0x8B; at[n++] = 0x40;                    // mov eax, [eax+disp8]
    at[n++] = (unsigned char)(0 - (int)kFrameReplaySlotOffset);
    { EmitStore(at + n, &g_stubRegs[9], 0); n += 6; }  // mov [replaySlotheld], eax
    at[n++] = 0x89; at[n++] = 0xE0;                    // mov eax, esp
    { EmitStore(at + n, &g_stubRegs[8], 0); n += 6; }  // mov [espAtPad], eax
    { EmitMovImm(at + n, 0, kPadMarker); n += 5; }     // mov eax, marker
    at[n++] = 0xC3;                                    // ret
    return n;
}

// The thunk: sentinels, flags, frame, then `call stub`; the pad returns into it and it
// restores the caller's registers before returning the marker in EAX.
unsigned EmitThunk(unsigned char* at, unsigned stubVa, unsigned frameVa, unsigned sentinel,
                   unsigned flagImm) {
    unsigned n = 0;
    at[n++] = 0x55;                                   // push ebp
    at[n++] = 0x53;                                   // push ebx
    at[n++] = 0x56;                                   // push esi
    at[n++] = 0x57;                                   // push edi
    { EmitMovImm(at + n, 5, frameVa); n += 5; }        // mov ebp, imm32 (the frame)
    { EmitMovImm(at + n, 0, sentinel); n += 5; }       // mov eax, sentinel
    { EmitMovImm(at + n, 3, sentinel); n += 5; }       // mov ebx, sentinel
    { EmitMovImm(at + n, 1, sentinel); n += 5; }       // mov ecx, sentinel
    { EmitMovImm(at + n, 2, sentinel); n += 5; }       // mov edx, sentinel
    { EmitMovImm(at + n, 6, sentinel); n += 5; }       // mov esi, sentinel
    { EmitMovImm(at + n, 7, sentinel); n += 5; }       // mov edi, sentinel
    at[n++] = 0x3D;                                    // cmp eax, imm32   (sets the flags)
    *(unsigned*)(at + n) = flagImm; n += 4;
    at[n++] = 0x89; at[n++] = 0x25;                    // mov [imm32], esp
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_stubEntry[0]; n += 4;
    at[n++] = 0x9C;                                    // pushfd
    at[n++] = 0x58;                                    // pop eax   (POP writes no flags)
    at[n++] = 0xA3;                                    // mov [imm32], eax
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_stubEntry[1]; n += 4;
    { EmitMovImm(at + n, 0, sentinel); n += 5; }       // mov eax, sentinel again (flags kept)
    at[n++] = 0xE8;                                    // call stub (rel32)
    *(int*)(at + n) = (int)(stubVa - (unsigned)(ULONG_PTR)(at + n + 4)); n += 4;
    at[n++] = 0x5F;                                    // pop edi
    at[n++] = 0x5E;                                    // pop esi
    at[n++] = 0x5B;                                    // pop ebx
    at[n++] = 0x5D;                                    // pop ebp
    at[n++] = 0xC3;                                    // ret (EAX = the pad's marker)
    return n;
}

// The condition codes `cmp a, b` leaves, computed in C so the test never hard-codes an
// EFLAGS image: CF (bit 0), PF (bit 2), ZF (bit 6), SF (bit 7), OF (bit 11).
unsigned ExpectedCmpFlags(unsigned a, unsigned b) {
    const unsigned r = a - b;
    unsigned f = 0;
    if (a == b) f |= 0x40u;                    // ZF
    if (a < b)  f |= 0x01u;                    // CF (unsigned borrow)
    if (r & 0x80000000u) f |= 0x80u;           // SF
    unsigned bits = 0;
    for (unsigned i = 0; i < 8; ++i) if (((unsigned char)r) & (1u << i)) ++bits;
    if ((bits & 1u) == 0u) f |= 0x04u;         // PF (parity of the low byte)
    const bool sa = (a & 0x80000000u) != 0u, sb = (b & 0x80000000u) != 0u;
    const bool sr = (r & 0x80000000u) != 0u;
    if (sa != sb && sr != sa) f |= 0x800u;     // OF (signed overflow)
    return f;
}

int StubExecSelfTest(unsigned* detail) {
    *detail = 0;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { *detail = 1; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offPad   = 0x100u;
    const unsigned offThunk = 0x200u;

    const unsigned len = BuildStub(page, pageVa);
    if (len != kStubLength) { VirtualFree(page, 0, MEM_RELEASE); *detail = 2; return 0; }
    EmitPad(page + offPad);
    EmitThunk(page + offThunk, pageVa, 0u /* patched per case */, 0x5A5A5A5Au, 1u);

    // Retarget ONLY the stub's rel32 FIELD (offset 21, instruction ends at 25) to the pad.
    *(int*)(page + kStubOffJmpRel32Field) =
        (int)((pageVa + offPad) - (pageVa + kStubOffJmpRel32Field + kStubRelFieldSize));
    if (!Rel32LandsOn(page, kStubOffJmpRel32Field, pageVa, pageVa + offPad)) {
        VirtualFree(page, 0, MEM_RELEASE);
        *detail = 3;
        return 0;
    }
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    FrameBlock frame;
    unsigned fail = 0;

    // The three cases, each with a DIFFERENT flag state, so "the flags came back exactly"
    // is proved three times and not once:
    //   * the host start's pass (0) ACTS, with the occupied team already canonical (0);
    //   * the dispatcher's pass (1) ACTS TOO - and on the NORMALISATION path, because its
    //     table carries the out-of-range team the live one-human table reads (-1), so the
    //     occupied row is rewritten as well;
    //   * any other argument REFUSES and leaves the copy byte-for-byte untouched.
    struct ExecCase { unsigned arg; unsigned expectCode; unsigned occupyTeam; unsigned expectTeam;
                      unsigned expectNormalize; unsigned flagImm; };
    const ExecCase cases[3] = {
        { kHostStartArg,  kSlOk,                  0u,      1u, 0u, 0x5A5A5A5Au },  // cmp equal
        { kDispatcherArg, kSlOk,                  kUnset,  1u, 1u, 0x5A5A5A5Bu },  // cmp below
        { 2u,             kSlRefuseArgUnsupported, 0u,     9u, 0u, 0x5A5A5A5Cu },  // ... and here
    };

    for (unsigned c = 0; c < 3 && !fail; ++c) {
        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0, 0, 0x9C4132u, 0u, cases[c].occupyTeam);
        SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
        TableSnapshot();
        const unsigned begin = TableBase(&g_testTable);
        BuildTestFrame(&frame, cases[c].arg, begin, 2u, 0);
        const unsigned sentinel = 0x5A5A5A5Au;
        // patch the thunk's frame operand and its `cmp` immediate for this case
        EmitThunk(page + offThunk, pageVa, FrameBlockFrame(&frame), sentinel, cases[c].flagImm);
        FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

        g_stubRegs[0] = g_stubRegs[1] = g_stubRegs[2] = g_stubRegs[3] = 0;
        g_stubRegs[4] = g_stubRegs[5] = g_stubRegs[6] = g_stubRegs[7] = 0;
        g_stubRegs[8] = g_stubRegs[9] = 0;
        g_stubEntry[0] = g_stubEntry[1] = 0;

        unsigned (__cdecl *thunk)(void) = (unsigned (__cdecl *)(void))(page + offThunk);
        const unsigned got = thunk();
        if (got != kPadMarker) { fail = 4 + c; break; }               // the exit is not the exit

        // --- the replay, on the real stack and the real registers ---------------
        if (g_stubRegs[5] != sentinel) { fail = 10 + c; break; }       // EDI := ESI
        if (g_stubRegs[9] != sentinel) { fail = 20 + c; break; }       // [EBP-0x14] := ESI
        // --- every other register is the one the site saw ----------------------
        if (g_stubRegs[0] != sentinel || g_stubRegs[1] != sentinel ||
            g_stubRegs[2] != sentinel || g_stubRegs[3] != sentinel ||
            g_stubRegs[4] != sentinel || g_stubRegs[6] != FrameBlockFrame(&frame)) {
            fail = 30 + c; break;
        }
        // --- THE FLAGS: exactly the ones the site saw --------------------------
        if (g_stubRegs[7] != g_stubEntry[1]) { fail = 40 + c; break; }
        if ((g_stubRegs[7] & 0x8C5u) != ExpectedCmpFlags(sentinel, cases[c].flagImm)) {
            fail = 50 + c; break;                                      // the thunk's own cmp worked
        }
        // --- THE STACK: entry ESP + 4 (the call's return address) --------------
        if (g_stubRegs[8] != g_stubEntry[0] - 4u) { fail = 60 + c; break; }
        // --- and the handler really ran, on the frame the stub passed ----------
        if (cases[c].expectCode == kSlOk) {
            if (*(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowKindOffset) != kKindSpare ||
                *(unsigned*)(g_testTable.rows + 1 * kRowStride + kRowTeamOffset) != cases[c].expectTeam) {
                fail = 70 + c; break;
            }
            if (cases[c].expectNormalize) {
                if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowTeamOffset) != kCanonicalTeam) {
                    fail = 90 + c; break;
                }
            } else if (*(unsigned*)(g_testTable.rows + 0 * kRowStride + kRowTeamOffset) !=
                       cases[c].occupyTeam) {
                fail = 95 + c; break;                                  // untouched when canonical
            }
        } else {
            if (TableTouched(&g_testTable) != 0) { fail = 80 + c; break; }
        }
    }

    // Product mode exercises the same emitted stub at the real mutation boundary. A valid
    // frozen-local snapshot must still repair its start-builder copy; VANILLA, a mismatched
    // generation, and a failed provider query must leave the native builder frame/table alone
    // while both displaced instructions, flags, registers, and stack still replay exactly.
    if (!fail) {
        const unsigned savedRequired = g_productSessionRequired;
        const bool savedOverride = g_productSessionTestOverride;
        const unsigned savedHeld = g_productSessionHeld;
        const LssSessionStateV1 savedState = g_lssProductSessionTestStateV1;
        const int savedAnswer = g_lssProductSessionTestQueryAnswersV1;
        g_productSessionRequired = 1u;
        g_productSessionTestOverride = true;
        g_lssProductSessionTestQueryAnswersV1 = 1;
        for (unsigned c = 0; c < 4u && !fail; ++c) {
            ProductSessionTestSetLocal();
            if (c == 1u) ProductSessionTestSetVanilla();
            if (c == 2u) g_lssProductSessionTestStateV1.freeze_generation = 0u;
            if (c == 3u) g_lssProductSessionTestQueryAnswersV1 = 0;
            BuildTestTable(&g_testTable);
            SetRow(&g_testTable, 0, 0, 0x9C4132u, 0u, 0u);
            SetRow(&g_testTable, 1, 0, kUnset, kUnset, 0u);
            TableSnapshot();
            BuildTestFrame(&frame, kHostStartArg, TableBase(&g_testTable), 2u, 0);
            const unsigned sentinel = 0x5A5A5A5Au;
            EmitThunk(page + offThunk, pageVa, FrameBlockFrame(&frame), sentinel,
                      0x5A5A5A5Au + c);
            FlushInstructionCache(GetCurrentProcess(), page, 0x1000);
            g_stubRegs[0] = g_stubRegs[1] = g_stubRegs[2] = g_stubRegs[3] = 0;
            g_stubRegs[4] = g_stubRegs[5] = g_stubRegs[6] = g_stubRegs[7] = 0;
            g_stubRegs[8] = g_stubRegs[9] = 0;
            g_stubEntry[0] = g_stubEntry[1] = 0;
            const unsigned sitesBefore = g_sites, guardsBefore = g_guardCalls;
            const unsigned heldBefore = g_productSessionHeld;
            unsigned (__cdecl *thunk)(void) = (unsigned (__cdecl *)(void))(page + offThunk);
            const unsigned got = thunk();
            if (got != kPadMarker || g_stubRegs[5] != sentinel ||
                g_stubRegs[9] != sentinel || g_stubRegs[7] != g_stubEntry[1] ||
                (g_stubRegs[7] & 0x8C5u) != ExpectedCmpFlags(sentinel, 0x5A5A5A5Au + c) ||
                g_stubRegs[8] != g_stubEntry[0] - 4u) {
                fail = 100u + c; break;
            }
            if (c == 0u) {
                if (g_sites != sitesBefore + 1u || g_guardCalls != guardsBefore + 1u ||
                    g_productSessionHeld != heldBefore ||
                    *(unsigned*)(g_testTable.rows + kRowStride + kRowKindOffset) != kKindSpare ||
                    *(unsigned*)(g_testTable.rows + kRowStride + kRowTeamOffset) != 1u) fail = 110u;
            } else if (g_sites != sitesBefore || g_guardCalls != guardsBefore ||
                       g_productSessionHeld != heldBefore + 1u || TableTouched(&g_testTable) != 0u) {
                fail = 120u + c;
            }
        }
        g_productSessionRequired = savedRequired;
        g_productSessionTestOverride = savedOverride;
        g_productSessionHeld = savedHeld;
        g_lssProductSessionTestStateV1 = savedState;
        g_lssProductSessionTestQueryAnswersV1 = savedAnswer;
    }

    if (fail) {
        Log("STUBEXECSELFTEST detail=%u (4+c=bad exit, 10+c=EDI not replayed, 20+c=[ebp-0x14] not "
            "replayed, 30+c=a register not the site's, 40+c=flags not the site's, 50+c=the thunk's "
            "flags setup, 60+c=stack not neutral, 70+c=the handler did not act, 80+c=wrote on a "
            "refusal, 90+c=the occupied team was not normalised, 95+c=a canonical occupied team was "
            "rewritten) page=0x%08X len=%u site=0x%08X entryEsp=0x%08X paddedEsp=0x%08X "
            "entryFlags=0x%08X padFlags=0x%08X regs(eax,ebx,ecx,edx,esi,edi,ebp,frame,replay)="
            "0x%08X,0x%08X,0x%08X,0x%08X,0x%08X,0x%08X,0x%08X,0x%08X,0x%08X",
            fail, pageVa, len, kSiteVa, g_stubEntry[0], g_stubRegs[8], g_stubEntry[1], g_stubRegs[7],
            g_stubRegs[0], g_stubRegs[1], g_stubRegs[2], g_stubRegs[3], g_stubRegs[4],
            g_stubRegs[5], g_stubRegs[6], FrameBlockFrame(&frame), g_stubRegs[9]);
    } else {
        Log("STUBEXECSELFTEST ok: the emitted %u bytes ran on this CPU - the handler got the "
            "frame the stub pushed, both stolen instructions were replayed (EDI := ESI and "
            "[ebp-0x14] := ESI), every register and the FLAGS came back exactly as the site had "
            "them, the stack was neutral, on the host start's pass AND on the dispatcher's "
            "(where the out-of-range occupied team was normalised to 0), while an unsupported "
            "argument left the copy byte-for-byte untouched",
            len);
    }
    VirtualFree(page, 0, MEM_RELEASE);
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 13b. the SECOND stub's executed check: the real 34 bytes, on the real CPU
// ===========================================================================
// The first site's executed check proves the ABI of a stub that pushes a REGISTER. This
// site's stub pushes a STACK SLOT and the engine's own root, replays a CALL whose callee
// pops its own arguments (`ret 8`), and must hand the engine's own continuation the AL that
// call returned - properties no byte dump can show. One executable page therefore holds:
//
//   * the stub itself (a copy of the emitted bytes, with its THREE host-impossible fields
//     retargeted for the check and nothing else changed: the absolute root operand - the
//     engine's `.data` does not exist in this host - the replayed call, pointed at a
//     SYNTHETIC validator, and the jmp, pointed at the landing pad);
//   * that synthetic validator: `mov al, <verdict>; ret 8`, i.e. exactly the callee's
//     calling-convention shape (`0x0041BA6D c2 08 00`) with a verdict the test chooses;
//   * a THUNK that loads six sentinels, sets the flags with a `cmp`, records the entry ESP
//     and the entry flags, pushes the site's OWN two arguments (out-code then GameInfo,
//     the order the engine pushes them) and `jmp`s to the stub - a `jmp`, not a `call`,
//     because that is what the patch does and it is what puts the GameInfo in the slot the
//     stub reads;
//   * a PAD (the stub's resume target) that records the flags and every register at the
//     exit, including the EAX the replayed call returned and the ESP the continuation
//     sees, restores the thunk's own callee-saved registers and returns to C.
unsigned g_matyStubRegs[10];   // 0 EAX, 1 EBX, 2 ECX, 3 EDX, 4 ESI, 5 EDI, 6 EBP, 7 flags, 8 ESP
unsigned g_matyStubEntry[2];   // 0 ESP before the two argument pushes, 1 the flags there
// The dword the executed check's COPY of the stub reads as the provenance ROOT. The module
// emits the engine's own 0x01335A78 there - an address this host does not have - so that
// ONE operand is retargeted; the READ the stub performs is what this check proves, together
// with the handler's comparison of the two pointers it receives.
unsigned g_matyStubRoot = 0;

// The synthetic validator: `mov al, imm8` + `ret 8`.
unsigned EmitMatyCallee(unsigned char* at, unsigned char verdict) {
    unsigned n = 0;
    at[n++] = 0xB0; at[n++] = verdict;         // mov al, <verdict>
    at[n++] = 0xC2; at[n++] = 0x08; at[n++] = 0x00;   // ret 8 (the callee pops both args)
    return n;
}

// The pad: record the replayed call's EAX and the flags first, then every register, then
// the ESP the continuation sees; restore the thunk's callee-saved registers and return.
unsigned EmitMatyPad(unsigned char* at) {
    unsigned n = 0;
    { EmitStore(at + n, &g_matyStubRegs[0], 0); n += 6; }  // mov [eax], eax
    at[n++] = 0x9C;                                        // pushfd
    at[n++] = 0x58;                                        // pop eax  (POP writes no flags)
    { EmitStore(at + n, &g_matyStubRegs[7], 0); n += 6; }  // mov [flags], eax
    { EmitStore(at + n, &g_matyStubRegs[1], 3); n += 6; }  // mov [ebx], ebx
    { EmitStore(at + n, &g_matyStubRegs[2], 1); n += 6; }  // mov [ecx], ecx
    { EmitStore(at + n, &g_matyStubRegs[3], 2); n += 6; }  // mov [edx], edx
    { EmitStore(at + n, &g_matyStubRegs[4], 6); n += 6; }  // mov [esi], esi
    { EmitStore(at + n, &g_matyStubRegs[5], 7); n += 6; }  // mov [edi], edi
    { EmitStore(at + n, &g_matyStubRegs[6], 5); n += 6; }  // mov [ebp], ebp
    at[n++] = 0x89; at[n++] = 0xE0;                        // mov eax, esp
    { EmitStore(at + n, &g_matyStubRegs[8], 0); n += 6; }  // mov [espAtPad], eax
    at[n++] = 0x5F;                                        // pop edi
    at[n++] = 0x5E;                                        // pop esi
    at[n++] = 0x5B;                                        // pop ebx
    at[n++] = 0x5D;                                        // pop ebp
    { EmitMovImm(at + n, 0, kPadMarker); n += 5; }         // mov eax, marker
    at[n++] = 0xC3;                                        // ret (into the C caller)
    return n;
}

// The thunk: sentinels, flags, the recorded ESP, then the site's own two pushes and a jmp.
unsigned EmitMatyThunk(unsigned char* at, unsigned stubVa, unsigned giVa, unsigned outCodeVa,
                       unsigned sentinel, unsigned flagImm) {
    unsigned n = 0;
    at[n++] = 0x55;                                   // push ebp
    at[n++] = 0x53;                                   // push ebx
    at[n++] = 0x56;                                   // push esi
    at[n++] = 0x57;                                   // push edi
    { EmitMovImm(at + n, 5, 0u); n += 5; }             // mov ebp, 0 (only a sentinel here)
    { EmitMovImm(at + n, 0, sentinel); n += 5; }       // mov eax, sentinel
    { EmitMovImm(at + n, 3, sentinel); n += 5; }       // mov ebx, sentinel
    { EmitMovImm(at + n, 1, sentinel); n += 5; }       // mov ecx, sentinel
    { EmitMovImm(at + n, 2, sentinel); n += 5; }       // mov edx, sentinel
    { EmitMovImm(at + n, 6, sentinel); n += 5; }       // mov esi, sentinel
    { EmitMovImm(at + n, 7, sentinel); n += 5; }       // mov edi, sentinel
    at[n++] = 0x3D;                                    // cmp eax, imm32  (sets the flags)
    *(unsigned*)(at + n) = flagImm; n += 4;
    at[n++] = 0x89; at[n++] = 0x25;                    // mov [imm32], esp
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_matyStubEntry[0]; n += 4;
    at[n++] = 0x9C;                                    // pushfd
    at[n++] = 0x58;                                    // pop eax   (POP writes no flags)
    at[n++] = 0xA3;                                    // mov [imm32], eax
    *(unsigned*)(at + n) = (unsigned)(ULONG_PTR)&g_matyStubEntry[1]; n += 4;
    { EmitMovImm(at + n, 0, sentinel); n += 5; }       // mov eax, sentinel again (flags kept)
    at[n++] = 0x68;                                    // push arg2 (out-code), as the engine does
    *(unsigned*)(at + n) = outCodeVa; n += 4;
    at[n++] = 0x68;                                    // push arg1 (GameInfo), the LAST push
    *(unsigned*)(at + n) = giVa; n += 4;
    at[n++] = 0xE9;                                    // jmp stub (rel32)
    *(int*)(at + n) = (int)(stubVa - (unsigned)(ULONG_PTR)(at + n + 4)); n += 4;
    return n;
}

int MatyStubExecSelfTest(unsigned* detail) {
    *detail = 0;
    unsigned char* page = (unsigned char*)VirtualAlloc(0, 0x1000, MEM_COMMIT | MEM_RESERVE,
                                                       PAGE_EXECUTE_READWRITE);
    if (!page) { *detail = 1; return 0; }
    const unsigned pageVa = (unsigned)(ULONG_PTR)page;
    const unsigned offCallee = 0x100u;
    const unsigned offPad    = 0x200u;
    const unsigned offThunk  = 0x300u;

    const unsigned len = BuildMatyStub(page, pageVa);
    if (len != kMatyStubLength) { VirtualFree(page, 0, MEM_RELEASE); *detail = 2; return 0; }
    // ... and the emitted bytes must be the DESIGNED ones before anything is retargeted for
    // this host: the skeleton, the root operand (0x01335A78) and both rel32 fields.
    if (!MatyStubFieldsConsistent(page, pageVa, len)) {
        VirtualFree(page, 0, MEM_RELEASE);
        *detail = 2;
        return 0;
    }
    EmitMatyPad(page + offPad);
    EmitMatyThunk(page + offThunk, pageVa, 0u /* patched per case */, 0u, 0x5A5A5A5Au, 1u);

    // Retarget the THREE fields this host cannot use as they are: the absolute root operand
    // (the engine's .data is not here), the replayed call (the engine's validator is not
    // here) and the jmp (the resume is not here). Every other byte is what the module
    // installs.
    *(unsigned*)(page + kMatyStubOffRootOperand) = (unsigned)(ULONG_PTR)&g_matyStubRoot;
    *(int*)(page + kMatyStubOffReplayField) =
        (int)((pageVa + offCallee) - (pageVa + kMatyStubOffReplayField + kStubRelFieldSize));
    *(int*)(page + kMatyStubOffJmpField) =
        (int)((pageVa + offPad) - (pageVa + kMatyStubOffJmpField + kStubRelFieldSize));
    if (!Rel32LandsOn(page, kMatyStubOffReplayField, pageVa, pageVa + offCallee) ||
        !Rel32LandsOn(page, kMatyStubOffJmpField, pageVa, pageVa + offPad)) {
        VirtualFree(page, 0, MEM_RELEASE);
        *detail = 3;
        return 0;
    }
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

    unsigned fail = 0;
    const unsigned sentinel = 0x5A5A5A5Au;
    // The cases, each with a DIFFERENT flag state and a different verdict from the
    // synthetic validator, so "the AL came back" is proved on baseline, product-allowed,
    // and product-held paths:
    //   * MATY last  -> the handler repairs the vector through the REAL stub;
    //   * no MATY    -> the handler finds nothing and writes nothing, and the stub's
    //                   continuation still sees the validator's verdict;
    //   * a wrong gi -> the handler refuses by name (maty_gi_mismatch) and writes nothing,
    //                   which is also the proof that the pointer came from the STACK SLOT
    //                   the thunk pushed and not from anywhere else.
    struct ExecCase { unsigned useWrongGi; unsigned withMaty; unsigned verdict; unsigned flagImm;
                      unsigned expectAct; unsigned product; unsigned productState; };
    const ExecCase cases[6] = {
        { 0u, 1u, 0x01u, 0x5A5A5A5Au, 1u, 1u, 0u }, // frozen LOCAL -> MATY repair
        { 0u, 0u, 0x00u, 0x5A5A5A5Bu, 0u, 0u, 0u }, // legacy: no MATY -> no write
        { 1u, 1u, 0x01u, 0x5A5A5A5Cu, 0u, 0u, 0u }, // legacy: wrong gi -> refused
        { 0u, 1u, 0x00u, 0x5A5A5A5Du, 0u, 1u, 1u }, // VANILLA -> native validator only
        { 0u, 1u, 0x01u, 0x5A5A5A5Eu, 0u, 1u, 2u }, // bad generation -> native validator
        { 0u, 1u, 0x00u, 0x5A5A5A5Fu, 0u, 1u, 3u }, // failed query -> native validator
    };

    const unsigned savedRequired = g_productSessionRequired;
    const bool savedOverride = g_productSessionTestOverride;
    const unsigned savedHeld = g_productSessionHeld;
    const LssSessionStateV1 savedState = g_lssProductSessionTestStateV1;
    const int savedAnswer = g_lssProductSessionTestQueryAnswersV1;
    for (unsigned c = 0; c < 6 && !fail; ++c) {
        g_productSessionRequired = cases[c].product;
        g_productSessionTestOverride = cases[c].product != 0u;
        g_lssProductSessionTestQueryAnswersV1 = 1;
        if (cases[c].product) {
            ProductSessionTestSetLocal();
            if (cases[c].productState == 1u) ProductSessionTestSetVanilla();
            if (cases[c].productState == 2u) g_lssProductSessionTestStateV1.freeze_generation = 0u;
            if (cases[c].productState == 3u) g_lssProductSessionTestQueryAnswersV1 = 0;
        }
        BuildMatyImage(2u);
        SetMatyPair(0, 0x5650544Bu, 1u);                                   // VPTK
        SetMatyPair(1, cases[c].withMaty ? kMatyId : 0x52535354u, 1u);     // MATY, or RSST
        MatySnapshot();
        const unsigned gi = cases[c].useWrongGi ? (MatyGiVa() + 8u) : MatyGiVa();
        g_matyStubRoot = MatyRootVa();          // what the stub's root operand now reads
        EmitMatyCallee(page + offCallee, (unsigned char)cases[c].verdict);
        EmitMatyThunk(page + offThunk, pageVa, gi, MatyVecVa(), sentinel, cases[c].flagImm);
        FlushInstructionCache(GetCurrentProcess(), page, 0x1000);

        for (unsigned i = 0; i < 10; ++i) g_matyStubRegs[i] = 0;
        g_matyStubEntry[0] = g_matyStubEntry[1] = 0;

        const unsigned heldBefore = g_productSessionHeld;
        const unsigned sitesBefore = g_matySites, guardsBefore = g_matyGuardCalls;
        unsigned (__cdecl *thunk)(void) = (unsigned (__cdecl *)(void))(page + offThunk);
        const unsigned got = thunk();
        if (got != kPadMarker) { fail = 4 + c; break; }                 // the exit is not the exit
        // --- the replayed call really ran, and its verdict is what the continuation sees
        if (g_matyStubRegs[0] != ((sentinel & 0xFFFFFF00u) | cases[c].verdict)) { fail = 10 + c; break; }
        // --- every callee-saved register is the one the site saw ------------------
        if (g_matyStubRegs[1] != sentinel || g_matyStubRegs[2] != sentinel ||
            g_matyStubRegs[3] != sentinel || g_matyStubRegs[4] != sentinel ||
            g_matyStubRegs[5] != sentinel || g_matyStubRegs[6] != 0u) { fail = 20 + c; break; }
        // --- THE FLAGS: the entry flags came back through popfd and the replayed call's
        // --- callee (`mov al` / `ret 8`) writes none, so they are the thunk's own.
        if (g_matyStubRegs[7] != g_matyStubEntry[1]) { fail = 30 + c; break; }
        if ((g_matyStubRegs[7] & 0x8C5u) != ExpectedCmpFlags(sentinel, cases[c].flagImm)) {
            fail = 40 + c; break;
        }
        // --- THE STACK: the callee's `ret 8` popped exactly the two arguments, so the
        // --- continuation sees the ESP the engine's own call leaves: the ESP the thunk had
        // --- before it pushed those two arguments.
        if (g_matyStubRegs[8] != g_matyStubEntry[0]) { fail = 50 + c; break; }
        // --- and the handler really ran on the pointer from the call's own slot ---------
        if (cases[c].expectAct) {
            if (MatyTouched() == 0u) { fail = 60 + c; break; }
            if (MatyEnd() != MatyVecVa() + 1u * kOptionStride) { fail = 70 + c; break; }
        } else {
            if (MatyTouched() != 0u) { fail = 80 + c; break; }
            if (MatyEnd() != MatyVecVa() + 2u * kOptionStride) { fail = 90 + c; break; }
        }
        if (cases[c].productState >= 1u) {
            if (g_productSessionHeld != heldBefore + 1u || g_matySites != sitesBefore ||
                g_matyGuardCalls != guardsBefore) { fail = 100 + c; break; }
        }
    }

    g_productSessionRequired = savedRequired;
    g_productSessionTestOverride = savedOverride;
    g_productSessionHeld = savedHeld;
    g_lssProductSessionTestStateV1 = savedState;
    g_lssProductSessionTestQueryAnswersV1 = savedAnswer;

    if (fail) {
        Log("MATYSTUBEXECSELFTEST detail=%u (4+c=bad exit, 10+c=the replayed verdict was not the "
            "continuation's EAX, 20+c=a register not the site's, 30+c=flags not the site's, "
            "40+c=the thunk's flags setup, 50+c=the stack is not the engine's, 60+c=the handler "
            "did not act, 70+c=the wrong end, 80+c=wrote on a refusal, 90+c=the wrong untouched "
            "end) page=0x%08X len=%u site=0x%08X entryEsp=0x%08X padEsp=0x%08X "
            "entryFlags=0x%08X padFlags=0x%08X regs(eax,ebx,ecx,edx,esi,edi,ebp)="
            "0x%08X,0x%08X,0x%08X,0x%08X,0x%08X,0x%08X,0x%08X",
            fail, pageVa, len, kMatySiteVa, g_matyStubEntry[0], g_matyStubRegs[8],
            g_matyStubEntry[1], g_matyStubRegs[7], g_matyStubRegs[0], g_matyStubRegs[1],
            g_matyStubRegs[2], g_matyStubRegs[3], g_matyStubRegs[4], g_matyStubRegs[5],
            g_matyStubRegs[6]);
    } else {
        Log("MATYSTUBEXECSELFTEST ok: the emitted %u bytes ran on this CPU - the handler got the "
            "GameInfo out of the CALL's own argument slot, the replayed `call 0x0041B9DC` ran and "
            "its verdict reached the continuation, every register and the FLAGS came back exactly "
            "as the site had them, the callee's `ret 8` left the continuation the ESP the engine's "
            "own call leaves, and a pointer that is not the GameInfo refused by name and wrote "
            "nothing", len);
    }
    VirtualFree(page, 0, MEM_RELEASE);
    *detail = fail;
    return fail ? 0 : 1;
}

// ===========================================================================
// 14. Exercise the handler and race repair on a synthetic builder frame.
//
//   row 0  occupied (uid set), team 0, race id 0xA5A5A5A5  <- the human's row, the one
//                                                            whose garbage id produced
//                                                            `debug A: 0 -1 4 1767413 0`
//   row 1  kind 2 (the row fix's own target), uid -1:-1, team 1, race id 0xFF
//   row 2  kind 2, uid -1:-1, team 1, race id 1                <- a valid neighbour that
//                                                                 must NOT be touched
// The frame's two race locals are pre-filled with DIFFERENT sentinels (0xCDCDCDCD /
// 0xABABABAB) so "the module wrote them" and "they happened to hold the right value"
// cannot be confused.
//
// What the check requires:
//   * exactly ONE row repaired - the two rows whose race id was already usable keep
//     their own value, and every other row field stays as the test wrote it;
//   * the three written dwords are exactly [frame-0x90], [frame-0x8C] and row0+0x70,
//     each equal to a race index inside 0..7, with the in-memory records agreeing;
//   * the same id was chosen for the frame's two dwords (the engine reads one as the
//     race id and one as the hero field of the SAME slot, so they must agree);
//   * the choice came from the module's own RNG - with the seed logged - which is what
//     makes the randomness reproducible from a run's evidence;
//   * a frame whose rows all carry usable ids is a NO-OP: nothing at all is written,
//     and the reason is counted as `already_ok`, not as a repair;
//   * the refusal paths write nothing and are named: a null frame, a frame whose race
//     window cannot be read, a frame whose race window cannot be written, and a frame
//     whose table has no rows.
// ===========================================================================
int StartRaceSelfTest(unsigned* detail) {
    // Release all three heap blocks through one exit.
    int r = 1;
    // BOTH buffers are HEAP allocations on purpose, and the reason is a measured one (two
    // failed revisions of this very check): with `static` storage GCC 15's -O2 dead-store
    // analysis overlapped the two objects, and with stack storage the frame block landed
    // 0x470 bytes below the table and its own 1 KB tail overlapped the table's head - in
    // both cases the frame's race dwords ALIASED table rows, so the check failed with
    // values that looked exactly like a repair bug. VirtualAlloc gives two ranges that are
    // guaranteed disjoint (and the check asserts the disjointness outright).
    const unsigned kFrameBytes = 0x400u;
    const unsigned kTableBytes = sizeof(TableBuf);
    unsigned char* frameMem = (unsigned char*)VirtualAlloc(0, kFrameBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* tableMem = (unsigned char*)VirtualAlloc(0, kTableBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    unsigned char* tableImg = (unsigned char*)VirtualAlloc(0, kTableBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!frameMem || !tableMem || !tableImg) {
        if (frameMem) VirtualFree(frameMem, 0, MEM_RELEASE);
        if (tableMem) VirtualFree(tableMem, 0, MEM_RELEASE);
        if (tableImg) VirtualFree(tableImg, 0, MEM_RELEASE);
        *detail = 40;
        return 0;
    }
    FrameBlock& frame = *(FrameBlock*)frameMem;
    TableBuf& table = *(TableBuf*)tableMem;
    // ... and the disjointness itself is asserted, because it is what the A/B distinction
    // of this check rests on: overlapping buffers would make every later assertion a
    // statement about the wrong object.
    {
        const unsigned fLo = (unsigned)(ULONG_PTR)frameMem, fHi = fLo + kFrameBytes;
        const unsigned tLo = (unsigned)(ULONG_PTR)tableMem, tHi = tLo + kTableBytes;
        if (fHi > tLo && tHi > fLo) {
            VirtualFree(frameMem, 0, MEM_RELEASE);
            VirtualFree(tableMem, 0, MEM_RELEASE);
            VirtualFree(tableImg, 0, MEM_RELEASE);
            *detail = 41;
            return 0;
        }
    }

    const unsigned kSentinelId   = 0xCDCDCDCDu;   // [frame-0x90]
    const unsigned kSentinelHero = 0xABABABABu;   // [frame-0x8C]
    const unsigned kRow0Race     = 0xA5A5A5A5u;   // the garbage the human's row carried

    // ---- 1. the ACTING case -------------------------------------------------
    BuildTestTable(&table);
    SetRow(&table, 0, 0u, 0x9C4132u, 0x00000000u, kCanonicalTeam);   // occupied, human
    SetRow(&table, 1, kKindPlaceholder, kUnset, kUnset, 1u);         // the row fix's target
    SetRow(&table, 2, kKindPlaceholder, kUnset, kUnset, 1u);         // a valid neighbour
    *(unsigned*)(table.rows + 0 * kRowStride + kRowRaceIdOffset) = kRow0Race;
    // The two neighbours carry VALID ids (0 and 2), so they are rows the repair must leave
    // alone - one valid id alone would not distinguish "skipped because valid" from
    // "skipped because it is not row 1".
    *(unsigned*)(table.rows + 1 * kRowStride + kRowRaceIdOffset) = 0u;
    *(unsigned*)(table.rows + 2 * kRowStride + kRowRaceIdOffset) = 2u;
    for (unsigned i = 0; i < sizeof(TableBuf); ++i) tableImg[i] = ((unsigned char*)&table)[i];

    BuildTestFrame(&frame, kHostStartArg, (unsigned)(ULONG_PTR)table.rows, 3u);
    unsigned frameVa = FrameBlockFrame(&frame);
    *(unsigned*)(frameVa - kFrameRaceIdOffset) = kSentinelId;
    *(unsigned*)(frameVa - kFrameHeroIdOffset) = kSentinelHero;

    // The race dwords as they stand BEFORE the handler runs, so the disabled case
    // can assert that nothing moved. Captured here rather than compared against
    // `tableImg` because the module's other rules legitimately write `kind`/`team` in
    // row 1, and because `BuildTestTable` itself gives each row a legal race id
    // (`i % kRaceCount`) - so "no row is legal" is not a property of this fixture.
    const unsigned raceBefore0 = *(const unsigned*)(table.rows + 0u * kRowStride + kRowRaceIdOffset);
    const unsigned raceBefore1 = *(const unsigned*)(table.rows + 1u * kRowStride + kRowRaceIdOffset);
    const unsigned raceBefore2 = *(const unsigned*)(table.rows + 2u * kRowStride + kRowRaceIdOffset);

    SlScan s;
    do {
        const int code = RunFixUp((const unsigned long*)frameVa, &s);
        if (code != kSlOk) { r = 1; break; }
        if (s.count != 3u || s.occupied != 1u || s.row != 1u) { r = 2; break; }
        const unsigned nowId = *(const unsigned*)(frameVa - kFrameRaceIdOffset);
        const unsigned nowHero = *(const unsigned*)(frameVa - kFrameHeroIdOffset);
        const unsigned row0 = *(const unsigned*)(table.rows + 0 * kRowStride + kRowRaceIdOffset);
        const unsigned row1 = *(const unsigned*)(table.rows + 1 * kRowStride + kRowRaceIdOffset);
        const unsigned row2 = *(const unsigned*)(table.rows + 2 * kRowStride + kRowRaceIdOffset);
        if (!kRaceRepairEnabled) {
            // DISABLED (Blocker C): the rule must write NOTHING - not the row, not the frame -
            // and it must still have been reached, so `refused` moves and every race dword is
            // byte-identical to the image taken before the call. This is the proof that the
            // module takes no race action at all while the branch contract is unproven, and it
            // replaces the acting case rather than deleting it: the numbers are asserted, the
            // direction is inverted.
            //
            // This branch exits through the single return below; r is its failure code.
            if (g_raceRepairs != 0u) { r = 50; }
            else if (g_raceAlreadyOk != 0u) { r = 51; }
            else if (g_raceRefused == 0u) { r = 52; }              // the rule WAS reached
            else if (g_raceBytesWritten != 0u) { r = 53; }
            else if (row0 != kRow0Race) { r = 54; }
            else if (row1 != 0u || row2 != 2u) { r = 55; }
            else if (nowId != kSentinelId || nowHero != kSentinelHero) { r = 56; }
            else {
                // ... and every race dword still holds EXACTLY what it held before the call:
                // nothing was written, so nothing moved. `row1`/`row2` are asserted against
                // the values captured before RunFixUp, which is the only comparison that
                // cannot be satisfied - or broken - by an accident of the fixture.
                if (row0 != raceBefore0) { r = 57; }
                else if (row1 != raceBefore1) { r = 59; }
                else if (row2 != raceBefore2) { r = 60; }
                // ... and the three values the check itself planted are still there, so a
                // passing run says WHICH state was left untouched.
                if (r == 1 && (row0 != kRow0Race || row1 != raceBefore1 || row2 != raceBefore2)) { r = 61; }
                // The refusal reason must stay enumerated, so a run can say WHY nothing
                // happened - and `no_frame` specifically would mean the rule never saw one.
                if (r == 1 && g_raceRefuseNoFrame) r = 58;
            }
            // Leave the do-while after the disabled case so acting-case assertions do not run.
            break;
        }
        // The repair itself, in the order the failure modes matter.
        if (!IsUsableRaceId(row0)) { r = 3; break; }              // the garbage id is gone
        if (nowId != row0 || nowHero != row0) { r = 4; break; }   // frame agrees with the row
        if (row1 != 0u) { r = 5; break; }                         // a valid id is not touched
        if (row2 != 2u) { r = 6; break; }                         // ... nor the second one
        // ... and the counts say exactly one repair, driven by the REAL handler.
        if (g_raceSites == 0u) { r = 7; break; }
        if (g_raceRepairs != 1u) { r = 8; break; }
        if (g_raceReadbackBad != 0u) { r = 9; break; }
        if (g_raceBytesWritten != 12u) { r = 10; break; }
        if (g_raceLastCount != 1u || g_raceLastRow[0] != 0u) { r = 11; break; }
        if (g_raceLastId[0] != row0) { r = 12; break; }
        if (g_raceLastOldRowId[0] != kRow0Race) { r = 13; break; }
        if (g_raceLastOldFrameId[0] != kSentinelId) { r = 14; break; }
        if (g_raceLastOccupied != row0) { r = 15; break; }
        if (g_raceSeed == 0u) { r = 16; break; }                  // the seed is recorded
        // No other byte of the table may have moved: compare against the image the test
        // wrote AFTER it configured its rows (a LOCAL reference - the row-fix check's
        // global g_testTablePristine is a snapshot of ITS table, and comparing against it
        // here would count this test's own deliberate setup as a handler write), and
        // allow ONLY row 0's race dword (the repair) plus the row fix's own kind and team
        // dwords on row 1.
        {
            unsigned offs[64];
            const unsigned char* cur = (const unsigned char*)&table;
            unsigned n = 0;
            for (unsigned i = 0; i < kTableBytes; ++i) {
                if (cur[i] != tableImg[i]) { if (n < 64u) offs[n] = i; ++n; }
            }
            if (n == 0u || n > 16u) { r = 17; break; }
            for (unsigned k = 0; k < n; ++k) {
                const unsigned rel = offs[k] - kTestCanary;
                const bool okRace = (rel >= 0 * kRowStride + kRowRaceIdOffset &&
                                     rel < 0 * kRowStride + kRowRaceIdOffset + 4u);
                const bool okKind = (rel >= 1 * kRowStride + kRowKindOffset &&
                                     rel < 1 * kRowStride + kRowKindOffset + 4u);
                const bool okTeam = (rel >= 1 * kRowStride + kRowTeamOffset &&
                                     rel < 1 * kRowStride + kRowTeamOffset + 4u);
                if (!okRace && !okKind && !okTeam) { r = 18; break; }
            }
            if (r != 1) break;
        }

        // ---- 2. the NO-OP case: every row already carries a usable id -----------
        {
            const unsigned repairs = g_raceRepairs;
            const unsigned sites = g_raceSites;
            const unsigned oldOk = g_raceAlreadyOk;
            const unsigned bytes = g_raceBytesWritten;
            BuildTestTable(&table);
            SetRow(&table, 0, 0u, 0x9C4132u, 0x00000000u, kCanonicalTeam);
            SetRow(&table, 1, kKindPlaceholder, kUnset, kUnset, 1u);
            SetRow(&table, 2, kKindPlaceholder, kUnset, kUnset, 1u);
            for (unsigned i = 0; i < 3u; ++i)
                *(unsigned*)(table.rows + i * kRowStride + kRowRaceIdOffset) = i;   // all valid
            BuildTestFrame(&frame, kHostStartArg, (unsigned)(ULONG_PTR)table.rows, 3u);
            *(unsigned*)(frameVa - kFrameRaceIdOffset) = kSentinelId;
            *(unsigned*)(frameVa - kFrameHeroIdOffset) = kSentinelHero;
            const int c2 = RunFixUp((const unsigned long*)frameVa, &s);
            if (c2 != kSlOk) { r = 20; break; }
            if (g_raceSites != sites + 1u) { r = 21; break; }
            if (g_raceAlreadyOk != oldOk + 1u) { r = 22; break; }
            if (g_raceRepairs != repairs) { r = 23; break; }       // no repair happened
            if (g_raceBytesWritten != bytes) { r = 24; break; }    // and no byte moved
            if (*(const unsigned*)(frameVa - kFrameRaceIdOffset) != kSentinelId) { r = 25; break; }
            if (*(const unsigned*)(frameVa - kFrameHeroIdOffset) != kSentinelHero) { r = 26; break; }
            for (unsigned i = 0; i < 3u; ++i)
                if (*(const unsigned*)(table.rows + i * kRowStride + kRowRaceIdOffset) != i) {
                    r = 27; break;
                }
            if (r != 1) break;
        }

        // ---- 3. the refusals: each named, each writing NOTHING -------------------
        {
            const unsigned refusals = g_raceRefused;
            const unsigned bytes = g_raceBytesWritten;
            const unsigned noFrame = g_raceRefuseNoFrame;
            const unsigned unread = g_raceRefuseFrameUnreadable;
            const unsigned unwrite = g_raceRefuseFrameUnwritable;
            const unsigned noRows = g_raceRefuseNoRows;

            RepairRaces(0, &s);
            if (g_raceRefused != refusals + 1u || g_raceRefuseNoFrame != noFrame + 1u) { r = 28; break; }
            RepairRaces((const unsigned long*)frameVa, 0);
            if (g_raceRefused != refusals + 2u) { r = 29; break; }
            // A frame so low in the address space that its race window cannot be mapped:
            // the read guard must refuse it (this host's zero page is not mapped).
            RepairRaces((const unsigned long*)0x20u, &s);
            if (g_raceRefused != refusals + 3u) { r = 30; break; }
            if (g_raceRefuseFrameUnreadable + g_raceRefuseFrameUnwritable != unread + unwrite + 1u) {
                r = 31; break;
            }
            // ... and a frame whose table has no rows: the no_rows guard.
            SlScan empty;
            empty.arg = kHostStartArg; empty.begin = (unsigned)(ULONG_PTR)table.rows;
            empty.count = 0u; empty.occupied = 1u; empty.occupiedRow = 0u; empty.occupiedTeam = 0u;
            empty.placeholder = 1u; empty.placeholders = 1u; empty.spareOffRange = 0u;
            empty.code = kSlOk; empty.row = 1u; empty.team = 1u; empty.normalizeOccupied = 0u;
            empty.teamClamped = 0u;
            RepairRaces((const unsigned long*)frameVa, &empty);
            if (g_raceRefused != refusals + 4u || g_raceRefuseNoRows != noRows + 1u) { r = 32; break; }
            if (g_raceBytesWritten != bytes) { r = 33; break; }    // refused => wrote nothing
        }
    } while (false);

    // ---- 4. the RNG: in range, and never the engine's -------------------------
    if (r == 1) {
        unsigned v[kRaceCount + 1u];
        for (unsigned i = 0; i < kRaceCount + 1u; ++i) v[i] = NextRaceIndex();
        for (unsigned i = 0; i < kRaceCount + 1u; ++i) if (!IsUsableRaceId(v[i])) { r = 34; break; }
        // Eight consecutive draws from one seed must not all be the same value: a stuck
        // RNG would make "random race" a constant without any visible failure.
        if (r == 1) {
            bool allSame = true;
            for (unsigned i = 1; i < kRaceCount + 1u; ++i) if (v[i] != v[0]) { allSame = false; break; }
            if (allSame) r = 35;
        }
        // ... and every race name the log prints must exist.
        if (r == 1) {
            for (unsigned i = 0; i < kRaceCount; ++i)
                if (!kRaceNames[i] || !kRaceNames[i][0]) { r = 36; break; }
        }
    }

    VirtualFree(tableImg, 0, MEM_RELEASE);
    VirtualFree(tableMem, 0, MEM_RELEASE);
    VirtualFree(frameMem, 0, MEM_RELEASE);
    // `r` is a FAILURE code, and 1 is its "nothing has failed yet" sentinel: the individual
    // steps gate themselves on `r == 1`, so it cannot double as a success value. Reporting it
    // as the detail made a passing check print `ok detail=1` while the three sibling checks
    // in this module print `ok detail=0` - a difference with no meaning that reads like one,
    // and exactly the kind of ambiguity a later session wastes time on. Zero on success.
    *detail = 0;
    return r == 1 ? 1 : 0;
}

int __cdecl TestReadTwoHumanContextValid(HostRaceTwoHumanOpenAiContext* out) {
    if (!out) return 0;
    out->hostHeroIndex = 0u;
    out->guestHeroIndex = 4u;
    out->hostUidLo = 0x9C4132u;
    out->hostUidHi = 0u;
    out->guestUidLo = 0xB1F5EAu;
    out->guestUidHi = 0u;
    return 1;
}

int __cdecl TestReadTwoHumanContextEqualUids(HostRaceTwoHumanOpenAiContext* out) {
    if (!out) return 0;
    out->hostHeroIndex = 0u;
    out->guestHeroIndex = 4u;
    out->hostUidLo = 0x9C4132u;
    out->hostUidHi = 0u;
    out->guestUidLo = 0x9C4132u;
    out->guestUidHi = 0u;
    return 1;
}

int __cdecl TestReadThreeHumanContextValid(HostRaceTwoHumanOpenAiContext* out) {
    if (!out) return 0;
    out->guestCount = 2u;
    out->hostHeroIndex = 0u;
    out->guestHeroIndex = 4u;
    out->guestHeroIndex2 = 5u;
    out->hostUidLo = 0x9C4132u;
    out->hostUidHi = 0u;
    out->guestUidLo = 0xB1F5EAu;
    out->guestUidHi = 0u;
    out->guestUidLo2 = 0x9C4134u;
    out->guestUidHi2 = 0u;
    return 1;
}

int SelfTest(char* detail, unsigned cap) {
    unsigned n = 0;
    detail[0] = '\0';
    const char* msg = 0;

    // the argument rule: BOTH population passes are accepted, anything else refuses
    if (DecideArg(kHostStartArg) != kSlOk) msg = "arg0_not_accepted;";
    else if (DecideArg(kDispatcherArg) != kSlOk) msg = "arg1_not_accepted;";
    else if (DecideArg(2u) != kSlRefuseArgUnsupported) msg = "arg2_accepted;";
    else if (DecideArg(kUnset) != kSlRefuseArgUnsupported) msg = "arg_unset_accepted;";

    // the row rule, every path
    if (!msg) {
        unsigned row = 99u, team = 99u, norm = 99u;
        if (DecideRows(3u, 1u, 1u, 0u, &row, &team, &norm) != kSlOk ||
            row != 1u || team != 1u || norm != 0u) msg = "rule_act_wrong;";
        else if (DecideRows(2u, 1u, 1u, 1u, &row, &team, &norm) != kSlOk ||
                 team != 0u || norm != 0u) msg = "rule_complement_wrong;";
        // Normalize an out-of-range occupied team to 0 and the placeholder to 1;
        // the caller clamps any third countable row separately.
        else if (DecideRows(2u, 1u, 1u, 2u, &row, &team, &norm) != kSlOk ||
                 norm != 1u || team != 1u) msg = "rule_normalise_team2_wrong;";
        else if (DecideRows(2u, 1u, 1u, kUnset, &row, &team, &norm) != kSlOk ||
                 norm != 1u || team != 1u) msg = "rule_normalise_unset_wrong;";
        else if (DecideRows(2u, 1u, 1u, 5u, &row, &team, &norm) != kSlOk ||
                 norm != 1u || team != 1u) msg = "rule_normalise_team5_wrong;";
        // Accept an out-of-range third row for normalization by the caller.
        else if (DecideRows(3u, 1u, 1u, kUnset, &row, &team, &norm) != kSlOk ||
                 norm != 1u || team != 1u) msg = "rule_unsupported_state_not_accepted;";
        else if (DecideRows(0u, 1u, 0u, 0u, &row, &team, &norm) != kSlRefuseCountRange)
            msg = "rule_count0_accepted;";
        else if (DecideRows(kMaxRows + 1u, 1u, 0u, 0u, &row, &team, &norm) != kSlRefuseCountRange)
            msg = "rule_count_over_accepted;";
        else if (DecideRows(2u, 1u, kNoPlaceholder, 0u, &row, &team, &norm) != kSlRefuseNoPlaceholder)
            msg = "rule_no_placeholder_accepted;";
        else if (DecideRows(2u, 1u, 5u, 0u, &row, &team, &norm) != kSlRefuseNoPlaceholder)
            msg = "rule_placeholder_past_count_accepted;";
        else if (DecideRows(2u, 2u, 0u, 0u, &row, &team, &norm) != kSlRefuseOccupiedNotOne)
            msg = "rule_two_occupied_accepted;";
        else if (DecideRows(2u, 0u, 0u, 0u, &row, &team, &norm) != kSlRefuseOccupiedNotOne)
            msg = "rule_zero_occupied_accepted;";
    }
    if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];

    // THE TEAM CLAMP, as a pure rule: it writes NOTHING for a team the histogram owns and
    // exactly kClampedTeam (1) for one it does not - which is what makes an already-legal
    // table come out byte-for-byte untouched.
    if (!detail[0]) {
        unsigned v = 99u;
        if (DecideTeamClamp(0u, &v) != 0 || v != 99u) msg = "clamp_team0_written;";
        else if (DecideTeamClamp(1u, &v) != 0 || v != 99u) msg = "clamp_team1_written;";
        else if (DecideTeamClamp(kUnset, &v) != 1 || v != kClampedTeam) msg = "clamp_unset_wrong;";
        else if (DecideTeamClamp(2u, &v) != 1 || v != kClampedTeam) msg = "clamp_team2_wrong;";
        else if (DecideTeamClamp(3u, &v) != 1 || v != kClampedTeam) msg = "clamp_team3_wrong;";
        else if (DecideTeamClamp(7u, &v) != 1 || v != kClampedTeam) msg = "clamp_team7_wrong;";
        // ... and with no output pointer it still answers the question it is asked
        else if (DecideTeamClamp(0u, 0) != 0) msg = "clamp_null_out0_wrong;";
        else if (DecideTeamClamp(kUnset, 0) != 1) msg = "clamp_null_out_unset_wrong;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // ---- THE SECOND SITE's pure rules --------------------------------------
    // What the MATY fix decides, and the read-back rule that says whether the one store
    // it makes actually took. Both are pure, so every path is testable without a game.
    if (!detail[0]) {
        unsigned moved = 99u;
        char four[8];
        if (DecideMatyDrop(3u, 2u, &moved) != kMatyOk || moved != 0u) msg = "maty_last_not_one_dword;";
        else if (DecideMatyDrop(4u, 1u, &moved) != kMatyOk || moved != 1u) msg = "maty_mid_not_moved;";
        else if (DecideMatyDrop(1u, 0u, &moved) != kMatyOk || moved != 0u) msg = "maty_single_pair_wrong;";
        else if (DecideMatyDrop(0u, 0u, &moved) != kMatyRefuseCountRange) msg = "maty_count0_accepted;";
        else if (DecideMatyDrop(kOptionCountMax + 1u, 0u, &moved) != kMatyRefuseCountRange)
            msg = "maty_count_over_accepted;";
        else if (DecideMatyDrop(2u, kMatyNoIndex, &moved) != kMatyRefuseIdxRange)
            msg = "maty_no_index_accepted;";
        else if (DecideMatyDrop(2u, 2u, &moved) != kMatyRefuseIdxRange) msg = "maty_idx_past_count_accepted;";
        else if (DecideMatyDrop(2u, 0u, 0) != kMatyOk) msg = "maty_rule_null_out_wrong;";
        else if (!MatyEndReadbackOk(0x1000u, 0x0FF8u, 0x0FF8u)) msg = "maty_readback_not_verified;";
        else if (MatyEndReadbackOk(0x1000u, 0x0FF8u, 0x0FF0u)) msg = "maty_readback_wrong_value_accepted;";
        else if (MatyEndReadbackOk(0x1000u, 0x1000u, 0x1000u)) msg = "maty_readback_unshrunk_accepted;";
        else if (MatyEndReadbackOk(0x1000u, 0x0FF0u, 0x0FF0u)) msg = "maty_readback_two_steps_accepted;";
        else {
            // the id renderer is the engine's own warner's order (MSB-first) and can never
            // emit a byte that would split a log line
            MatyIdChars(kMatyId, four);
            if (lstrcmpA(four, "MATY") != 0) msg = "maty_id_render_wrong;";
            else {
                MatyIdChars(0x00010203u, four);
                if (four[0] != '.' || four[1] != '.' || four[2] != '.' || four[3] != '.')
                    msg = "maty_id_render_unsafe;";
                else {
                    MatyIdChars(0x5650544Bu, four);
                    if (lstrcmpA(four, "VPTK") != 0) msg = "maty_ls_id_render_wrong;";
                }
            }
        }
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // the engine's own uid test, and the placeholder test
    if (!detail[0]) {
        if (!UidPairSet(0x9C4132u, 0u)) msg = "uid_set_wrong;";
        else if (UidPairSet(kUnset, kUnset)) msg = "uid_unset_wrong;";
        else if (!UidPairSet(kUnset, 0u)) msg = "uid_engine_test_wrong;";   // (lo & hi) != -1
        else if (!IsPlaceholder(0u, kUnset, kUnset)) msg = "placeholder_test_wrong;";
        else if (IsPlaceholder(2u, kUnset, kUnset)) msg = "kind2_is_placeholder;";
        else if (IsPlaceholder(0u, 0u, kUnset)) msg = "half_unset_is_placeholder;";
        else if (!IsCountableKind(2u) || !IsCountableKind(3u) ||
                 !IsCountableKind(4u) || !IsCountableKind(5u)) msg = "countable_kind_wrong;";
        else if (IsCountableKind(0u) || IsCountableKind(1u) || IsCountableKind(7u))
            msg = "kind_not_countable_marked_countable;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // the constants the module pins must be the analysed ones
    if (!detail[0]) {
        if (kSiteVa != 0x004461FFu) msg = "site_va_wrong;";
        else if (kSiteSteal != 5u) msg = "site_steal_wrong;";
        else if (kSiteBytes[0] != 0x8B || kSiteBytes[1] != 0xFE ||
                 kSiteBytes[2] != 0x89 || kSiteBytes[3] != 0x75 || kSiteBytes[4] != 0xEC)
            msg = "site_bytes_wrong;";
        else if (kReplay2Va != kReplay1Va + 2u) msg = "replay_order_wrong;";
        else if (kResumeVa != kSiteVa + kSiteSteal) msg = "resume_not_after_window;";
        else if (kResumeBytes[0] != 0xE8 || kResumeBytes[4] != 0xFF) msg = "resume_bytes_wrong;";
        else if (kBuilderEntryVa != 0x0044618Cu) msg = "builder_entry_wrong;";
        else if (kFrameArgOffset != 8u) msg = "frame_arg_offset_wrong;";
        else if (kFrameTableBeginOffset != 0x1E8u) msg = "frame_table_begin_wrong;";
        else if (kFrameTableCountOffset != 0x1E0u) msg = "frame_table_count_wrong;";
        else if (kRowStride != 0xC8u) msg = "row_stride_wrong;";
        else if (kRowTeamOffset != 0x68u) msg = "row_team_offset_wrong;";
        else if (kKindSpare != 2u) msg = "kind_spare_wrong;";
        else if (kHostStartArg != 0u) msg = "host_start_arg_wrong;";
        // the clamp, and the frame cells it exists to protect
        else if (kClampedTeam != 1u) msg = "clamped_team_wrong;";
        else if (kMaxOccupiedTeam != 1u) msg = "max_team_wrong;";
        else if (kFrameHistOffset != 0x3Cu) msg = "frame_hist_offset_wrong;";
        else if (kFrameBoundOffset != kFrameHistOffset + 4u) msg = "frame_bound_not_below_hist;";
        // Pin the bound store, two-dword histogram, team-indexed increment, and
        // equality exit used by the clamp rationale.
        else if (kLoopBoundStoreVa != 0x00446449u || kLoopBoundStoreBytes[0] != 0x89 ||
                 kLoopBoundStoreBytes[1] != 0x5D || kLoopBoundStoreBytes[2] != 0xC0)
            msg = "loop_bound_store_wrong;";
        else if (kLoopHistZeroVa != 0x00446490u || kLoopHistZeroBytes[3] != 0x7D ||
                 kLoopHistZeroBytes[4] != 0xC4) msg = "loop_hist_zero_wrong;";
        else if (kLoopTeamLoadVa != 0x00446517u || kLoopTeamLoadBytes[2] != kRowTeamOffset)
            msg = "loop_team_load_wrong;";
        else if (kLoopHistLeaVa != 0x0044651Au || kLoopHistLeaBytes[0] != 0x8D ||
                 kLoopHistLeaBytes[3] != 0xC4) msg = "loop_hist_lea_wrong;";
        else if (kLoopHistIncVa != 0x0044651Eu || kLoopHistIncBytes[0] != 0xFF ||
                 kLoopHistIncBytes[1] != 0x00) msg = "loop_hist_inc_wrong;";
        else if (kLoopExitCmpVa != 0x0044689Cu || kLoopExitCmpBytes[0] != 0x3B)
            msg = "loop_exit_cmp_wrong;";
        else if (kLoopExitJneVa != 0x0044689Fu || kLoopExitJneBytes[0] != 0x0F ||
                 kLoopExitJneBytes[1] != 0x85) msg = "loop_exit_jne_wrong;";
        else if (kStubLength != 25u) msg = "stub_length_constant_wrong;";
        else if (kStubOffJmpRel32Field != 21u) msg = "stub_rel32_field_off_wrong;";
        else if (kStubOffJmpRel32Field + kStubRelFieldSize != kStubLength)
            msg = "stub_rel32_field_not_at_end;";
        else if (kMaxRows < 3u || kMaxRows > 8u) msg = "max_rows_unreasonable;";
        // ---- the second site's pinned numbers ---------------------------------
        else if (kMatySiteVa != 0x0045BA6Fu) msg = "maty_site_va_wrong;";
        else if (kMatySiteSteal != 5u) msg = "maty_site_steal_wrong;";
        else if (kMatySiteBytes[0] != 0xE8 || kMatySiteBytes[1] != 0x68 ||
                 kMatySiteBytes[2] != 0xFF || kMatySiteBytes[3] != 0xFB ||
                 kMatySiteBytes[4] != 0xFF) msg = "maty_site_bytes_wrong;";
        else if (kMatyCallVa != 0x0041B9DCu) msg = "maty_call_target_wrong;";
        else if (kMatyResumeVa != kMatySiteVa + kMatySiteSteal) msg = "maty_resume_not_after_window;";
        else if (kMatyResumeBytes[0] != 0x84 || kMatyResumeBytes[1] != 0xC0) msg = "maty_resume_bytes_wrong;";
        else if (kStartGameEntryVa != 0x0045B9EBu) msg = "startgame_entry_wrong;";
        else if (kGameInfoRootVa != 0x01335A78u || kGameInfoOffset != 0x118u)
            msg = "gameinfo_provenance_wrong;";
        else if (kOptionVecOffset != 0xD60u || kOptionEndOffset != 0xD64u ||
                 kOptionCapOffset != 0xD68u) msg = "option_header_offsets_wrong;";
        else if (kOptionStride != 8u || kOptionHeaderSize != 0xCu) msg = "option_stride_wrong;";
        else if (kMatyId != 0x4D415459u) msg = "maty_id_wrong;";
        else if (kOptionCountMax != 64u) msg = "option_count_max_wrong;";
        // the ordering proof the README states: the row site, then the builder's option
        // copy, then the mod-validator call
        else if (!(kSiteVa < kBuilderOptionCopyVa && kBuilderOptionCopyVa < kMatySiteVa))
            msg = "maty_ordering_wrong;";
        else if (kMatyStubLength != 34u) msg = "maty_stub_length_wrong;";
        else if (kMatyStubArgDisp != 4u + 32u + 4u) msg = "maty_stub_arg_disp_wrong;";
        else if (kMatyStubArgBytes != 8u) msg = "maty_stub_arg_bytes_wrong;";
        else if (kMatyStubOffRootOperand != kMatyStubOffRootPush + 2u)
            msg = "maty_stub_root_operand_off_wrong;";
        else if (kMatyStubOffArgPush != kMatyStubOffRootPush + 6u)
            msg = "maty_stub_arg_push_off_wrong;";
        else if (kMatyStubOffReplay + 5u != kMatyStubOffJmpResume ||
                 kMatyStubOffJmpField + kStubRelFieldSize != kMatyStubLength)
            msg = "maty_stub_offsets_wrong;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // the stub, in memory: the whole 25-byte skeleton, at the contract's offsets
    if (!detail[0]) {
        unsigned char code[128];
        unsigned codeVa = (unsigned)(ULONG_PTR)code;   // only used for the rel32 field
        unsigned len = BuildStub(code, codeVa);
        if (len != kStubLength) msg = "stub_length_wrong;";
        else if (code[0] != 0x9C || code[1] != 0x60 || code[2] != 0x55) msg = "stub_prologue_wrong;";
        else if (code[3] != 0xB8 || code[8] != 0xFF || code[9] != 0xD0) msg = "stub_call_wrong;";
        else if (code[10] != 0x83 || code[11] != 0xC4 || code[12] != 0x04) msg = "stub_cleanup_wrong;";
        else if (code[13] != 0x61 || code[14] != 0x9D) msg = "stub_restore_wrong;";
        else if (code[15] != 0x8B || code[16] != 0xFE) msg = "stub_replay1_wrong;";
        else if (code[17] != 0x89 || code[18] != 0x75 || code[19] != 0xEC) msg = "stub_replay2_wrong;";
        else if (code[20] != 0xE9) msg = "stub_jmp_wrong;";
        else if (!StubFieldsConsistent(code, codeVa, len)) msg = "stub_fields_wrong;";
        else if (StubFieldsConsistent(code, codeVa + 0x10000u, len)) msg = "stub_fields_not_checked;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // The ESP model of the emitted bytes: the one argument slot, the `add esp,4`, the
    // `popad`+`popfd` pair that returns the stack AND the flags, and the replayed store's
    // displacement.
    if (!detail[0]) {
        char sd[96];
        int rc = StubReadSelfTest(sd, sizeof(sd));
        if (rc != 0) for (unsigned i = 0; sd[i] && n + 1 < cap; ++i) detail[n++] = sd[i];
    }

    // ---- THE SECOND SITE's stub, in memory: the 34-byte skeleton, its root operand, its
    // ---- TWO rel32 fields (the replayed validator call and the resume) and its own ESP
    // ---- model.
    if (!detail[0]) {
        unsigned char code[128];
        const unsigned codeVa = (unsigned)(ULONG_PTR)code;
        const unsigned len = BuildMatyStub(code, codeVa);
        if (len != kMatyStubLength) msg = "maty_stub_length_wrong;";
        else if (code[0] != 0x9C || code[1] != 0x60) msg = "maty_stub_prologue_wrong;";
        else if (code[2] != 0xFF || code[3] != 0x35) msg = "maty_stub_root_push_wrong;";
        else if (code[8] != 0xFF || code[9] != 0x74 || code[10] != 0x24 ||
                 code[11] != (unsigned char)kMatyStubArgDisp) msg = "maty_stub_arg_push_wrong;";
        else if (code[12] != 0xB8) msg = "maty_stub_handler_wrong;";
        else if (code[17] != 0xFF || code[18] != 0xD0) msg = "maty_stub_call_wrong;";
        else if (code[19] != 0x83 || code[20] != 0xC4 ||
                 code[21] != (unsigned char)kMatyStubArgBytes) msg = "maty_stub_cleanup_wrong;";
        else if (code[22] != 0x61 || code[23] != 0x9D) msg = "maty_stub_restore_wrong;";
        else if (code[24] != 0xE8) msg = "maty_stub_replay_wrong;";
        else if (code[29] != 0xE9) msg = "maty_stub_jmp_wrong;";
        else if (!MatyStubFieldsConsistent(code, codeVa, len)) msg = "maty_stub_fields_wrong;";
        else if (MatyStubFieldsConsistent(code, codeVa + 0x10000u, len))
            msg = "maty_stub_fields_not_checked;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    if (!detail[0]) {
        char sd[96];
        int rc = MatyStubReadSelfTest(sd, sizeof(sd));
        if (rc != 0) for (unsigned i = 0; sd[i] && n + 1 < cap; ++i) detail[n++] = sd[i];
    }

    // The allocation may land on the far side of the 32-bit wrap, where a 64-bit range
    // check would reject a valid stub - for BOTH stubs, and each must still NOT verify at
    // an address it was not built for.
    if (!detail[0]) {
        unsigned char wrapped[128];
        const unsigned kFarVa = 0xFFF00000u;
        const unsigned wlen = BuildMatyStub(wrapped, kFarVa);
        if (!MatyStubFieldsConsistent(wrapped, kFarVa, wlen)) msg = "maty_wrapped_stub_rejected;";
        else if (MatyStubFieldsConsistent(wrapped, 0x00400000u, wlen))
            msg = "maty_wrapped_stub_misverified;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // the pushad slot indices the game-state telemetry's live-validated code depends on must be the
    // ones this module's ESP model uses
    if (!detail[0]) {
        if (kIdxEsi != kIdxCheckEsiExpected) msg = "idx_esi_wrong;";
        else if (kIdxEax != kIdxCheckEaxExpected) msg = "idx_eax_wrong;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // The allocation may land on the far side of the 32-bit wrap, where a 64-bit range
    // check would reject a valid stub. The rel32 field must verify at such an address too
    // (wrapped arithmetic is exact), and must NOT verify at an address it was not built for.
    if (!detail[0]) {
        unsigned char wrapped[128];
        const unsigned kFarVa = 0xFFF00000u;
        unsigned wlen = BuildStub(wrapped, kFarVa);
        if (!StubFieldsConsistent(wrapped, kFarVa, wlen)) msg = "wrapped_stub_rejected;";
        else if (StubFieldsConsistent(wrapped, 0x00400000u, wlen)) msg = "wrapped_stub_misverified;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // Exercise modulo-2^32 rel32 encoding at an allocation address across x86 wrap.
    if (!detail[0]) {
        unsigned char wrapped[128];
        const unsigned kFarVa = 0xFFE10000u;
        const unsigned kTestHandlerVa = 0x12345678u;
        const unsigned len = BuildHostRaceRacePublishStub(
            wrapped, kFarVa, kTestHandlerVa, kHostRaceRaceBeforeResumeVa,
            kHostRaceRaceBeforeSiteBytes, kHostRaceRaceBeforeSiteSteal);
        if (len != kHostRaceRacePublishStubLength ||
            !HostRaceRacePublishStubConsistent(wrapped, kFarVa, len, kTestHandlerVa,
                                          kHostRaceRaceBeforeSiteBytes,
                                          kHostRaceRaceBeforeResumeVa))
            msg = "host_race_race_wrapped_stub_rejected;";
        else if (HostRaceRacePublishStubConsistent(wrapped, 0x00400000u, len, kTestHandlerVa,
                                              kHostRaceRaceBeforeSiteBytes,
                                              kHostRaceRaceBeforeResumeVa))
            msg = "host_race_race_wrapped_stub_misverified;";
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // Exercise log path acceptance inside the module directory and refusal for
    // other Steam paths without creating or arming either path.
    if (!detail[0]) {
        const char* self = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                           "Retribution\\LSS\\dow2-last-stand\\modules";
        char cand[MAX_PATH];
        wsprintfA(cand, "%s\\start_slots_logs\\start_slots-1.log", self);
        unsigned refused = 9u, steam = 9u;
        const char* reason = "seed";
        if (!SteamPath(cand)) msg = "log_self_dir_not_steam_shaped;";
        else if (!LogOpenCandidateIn(self, cand, false, &refused, &steam, &reason))
            msg = "log_self_dir_refused;";
        else if (refused != 0u || steam != 1u || lstrcmpA(reason, "dll_dir_steam_allowed") != 0)
            msg = "log_self_dir_reason_wrong;";
        else {
            const char* other = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Dawn of War II - "
                                "Retribution\\artifacts\\game_state\\vanilla\\start_slots_logs\\start_slots-1.log";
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

    // Exercise 2-human AI context, table-scan, builder-row, and Reader arg=7 loop guards.
    if (!detail[0]) {
        const unsigned savedRequired = g_productSessionRequired;
        const bool savedOverride = g_productSessionTestOverride;
        const HostRaceTwoHumanTestReaderFn savedReader = g_hostRaceTwoHumanTestReader;

        LssSessionStateV1 fakeTwoHuman = {};
        fakeTwoHuman.abi_version = LSS_SESSION_STATE_ABI_V1;
        fakeTwoHuman.struct_size = (LssU32)sizeof(fakeTwoHuman);
        fakeTwoHuman.phase = LSS_SESSION_FROZEN;
        fakeTwoHuman.start_kind = LSS_START_LOCAL;
        fakeTwoHuman.global_mode = LSS_MODE_AI;
        fakeTwoHuman.legacy_mode = 2u;
        fakeTwoHuman.generation = 7u;
        fakeTwoHuman.freeze_generation = 7u;
        fakeTwoHuman.validity = LSS_SNAPSHOT_SELECTION_VALID | LSS_SNAPSHOT_TUPLE_VALID;
        fakeTwoHuman.slots[0].kind = LSS_SLOT_HUMAN;
        fakeTwoHuman.slots[0].fields = LSS_SLOT_HAS_KIND;
        fakeTwoHuman.slots[1].kind = LSS_SLOT_AI_RANDOM;
        fakeTwoHuman.slots[1].fields = LSS_SLOT_HAS_KIND | LSS_SLOT_HAS_LEVEL;
        fakeTwoHuman.slots[1].level = 15u;

        g_productSessionRequired = 1u;
        g_productSessionTestOverride = true;

        HostRaceTwoHumanOpenAiContext ctx = {};
        const char* why = 0;
        if (!IsFrozenTwoHumanOpenAi(&fakeTwoHuman)) {
            msg = "host_race_two_human_session_predicate_wrong;";
        }
        g_hostRaceTwoHumanTestReader = &TestReadTwoHumanContextEqualUids;
        if (!msg && HostRaceReadTwoHumanOpenAiContext(&ctx, &why)) {
            msg = "host_race_two_human_equal_uids_accepted;";
        }
        g_hostRaceTwoHumanTestReader = &TestReadTwoHumanContextValid;
        if (!msg && (!HostRaceReadTwoHumanOpenAiContext(&ctx, &why) ||
                     ctx.hostHeroIndex != 0u || ctx.guestHeroIndex != 4u)) {
            msg = "host_race_two_human_valid_ctx_refused;";
        }

        BuildTestTable(&g_testTable);
        SetRow(&g_testTable, 0u, kHostRaceBuilderHumanKind, 0x9C4132u, 0u, 0u);
        SetRow(&g_testTable, 1u, kHostRaceBuilderHumanKind, 0xB1F5EAu, 0u, 0u);
        SetRow(&g_testTable, 2u, kKindSpare, kHostRaceUnsetUid, kHostRaceUnsetUid, 1u);
        FrameBlock bFrame;
        BuildTestFrame(&bFrame, kHostStartArg, TableBase(&g_testTable), 3u);
        const unsigned bFrameVa = FrameBlockFrame(&bFrame);
        HostRaceBuilderHostRowFacts rowFacts = {};
        bool isHuman = false;
        unsigned heroIdx = 99u;

        *(unsigned*)(bFrameVa - kHostRaceBuilderFrameIndexOffset) = 0u;
        if (!msg && (!HostRaceReadTwoHumanBuilderRow(bFrameVa, TableRow(&g_testTable, 0u), ctx,
                                                &rowFacts, &isHuman, &heroIdx, &why) ||
                     !isHuman || heroIdx != 0u || rowFacts.uidLo != 0x9C4132u)) {
            msg = "host_race_two_human_host_row_wrong;";
        }
        *(unsigned*)(bFrameVa - kHostRaceBuilderFrameIndexOffset) = 1u;
        if (!msg && (!HostRaceReadTwoHumanBuilderRow(bFrameVa, TableRow(&g_testTable, 1u), ctx,
                                                &rowFacts, &isHuman, &heroIdx, &why) ||
                     !isHuman || heroIdx != 4u || rowFacts.uidLo != 0xB1F5EAu)) {
            msg = "host_race_two_human_guest_row_wrong;";
        }
        *(unsigned*)(bFrameVa - kHostRaceBuilderFrameIndexOffset) = 2u;
        if (!msg && (!HostRaceReadTwoHumanBuilderRow(bFrameVa, TableRow(&g_testTable, 2u), ctx,
                                                &rowFacts, &isHuman, &heroIdx, &why) ||
                     isHuman)) {
            msg = "host_race_two_human_ai_row_marked_human;";
        }

        HostRaceTwoHumanOpenAiContext sameCtx = ctx;
        sameCtx.guestHeroIndex = 0u;
        if (!msg) {
            for (unsigned r = 0u; r < 2u; ++r) {
                const unsigned loopArg = (r == 0u) ? kHostRaceRequiredArg : kHostRaceReaderPostLoopArg;
                const bool argOk = (loopArg == kHostRaceRequiredArg) ||
                    (r > 0u && loopArg == kHostRaceReaderPostLoopArg);
                unsigned uidLoR = 0u, uidHiR = 0u;
                if (!argOk ||
                    !HostRaceReadTwoHumanTableHero(TableBase(&g_testTable), 3u, kRowStride,
                                              kRowKindOffset, kRowUidLoOffset, kRowUidHiOffset,
                                              TableRow(&g_testTable, r), sameCtx,
                                              &isHuman, &heroIdx, &uidLoR, &uidHiR, &why) ||
                    !isHuman || heroIdx != 0u) {
                    msg = "host_race_two_human_same_hero_reader_loop_wrong;";
                    break;
                }
            }
        }

        SetRow(&g_testTable, 2u, kHostRaceBuilderHumanKind, 0x777777u, 0u, 0u);
        if (!msg && HostRaceReadTwoHumanTableHero(TableBase(&g_testTable), 3u, kRowStride,
                                             kRowKindOffset, kRowUidLoOffset, kRowUidHiOffset,
                                             TableRow(&g_testTable, 1u), ctx,
                                             &isHuman, &heroIdx, 0, 0, &why)) {
            msg = "host_race_two_human_unexpected_uid_accepted;";
        }
        SetRow(&g_testTable, 2u, kHostRaceBuilderHumanKind, 0xB1F5EAu, 0u, 0u);
        if (!msg && HostRaceReadTwoHumanTableHero(TableBase(&g_testTable), 3u, kRowStride,
                                             kRowKindOffset, kRowUidLoOffset, kRowUidHiOffset,
                                             TableRow(&g_testTable, 1u), ctx,
                                             &isHuman, &heroIdx, 0, 0, &why)) {
            msg = "host_race_two_human_dup_uid_accepted;";
        }

        // Exercise 3-human AI context and occupied == 3 without placeholder row.
        LssSessionStateV1 fakeThreeHuman = fakeTwoHuman;
        fakeThreeHuman.slots[1].kind = LSS_SLOT_HUMAN;
        fakeThreeHuman.slots[1].fields = LSS_SLOT_HAS_KIND;
        fakeThreeHuman.slots[1].level = 0u;
        HostRaceTwoHumanOpenAiContext ctx3 = {};
        if (!msg && !IsFrozenThreeHumanOpenAi(&fakeThreeHuman)) {
            msg = "host_race_three_human_session_predicate_wrong;";
        }
        g_hostRaceTwoHumanTestReader = &TestReadThreeHumanContextValid;
        if (!msg && (!HostRaceReadTwoHumanOpenAiContext(&ctx3, &why) ||
                     ctx3.guestCount != 2u || ctx3.guestHeroIndex2 != 5u)) {
            msg = "host_race_three_human_valid_ctx_refused;";
        }
        SetRow(&g_testTable, 2u, kHostRaceBuilderHumanKind, 0x9C4134u, 0u, 0u);
        *(unsigned*)(bFrameVa - kHostRaceBuilderFrameIndexOffset) = 2u;
        if (!msg && (!HostRaceReadTwoHumanBuilderRow(bFrameVa, TableRow(&g_testTable, 2u), ctx3,
                                                &rowFacts, &isHuman, &heroIdx, &why) ||
                     !isHuman || heroIdx != 5u || rowFacts.uidLo != 0x9C4134u)) {
            msg = "host_race_three_human_guest2_row_wrong;";
        }

        g_hostRaceTwoHumanTestReader = savedReader;
        g_frameRefAt = 0;
        g_productSessionTestOverride = savedOverride;
        g_productSessionRequired = savedRequired;
        if (msg) for (unsigned i = 0; msg[i] && n + 1 < cap; ++i) detail[n++] = msg[i];
    }

    // PASS means NOTHING was appended.
    const int passed = (n == 0);
    if (passed) {
        const char* m = "selftest_ok";
        for (unsigned i = 0; m[i] && n + 1 < cap; ++i) detail[n++] = m[i];
    }
    detail[n] = '\0';
    return passed;
}
} // namespace sl

// The 32-bit self-test host runs synthetic checks without a game process.
// Report accepted module-directory paths and refused external Steam paths.
extern "C" __declspec(dllexport) const char* SlLogReason() { return sl::g_logReason; }
extern "C" __declspec(dllexport) unsigned SlLogRefused() { return sl::g_logRefused; }
// The two predicates, exported so a host can ask the SAME rule the write path obeys.
extern "C" __declspec(dllexport) unsigned SlSteamPath(const char* p) {
    return sl::SteamPath(p) ? 1u : 0u;
}
extern "C" __declspec(dllexport) unsigned SlUnderSelfDir(const char* p) {
    return sl::UnderSelfDir(p) ? 1u : 0u;
}

extern "C" __declspec(dllexport) int SlSelfTest(char* detail, unsigned cap) {
    return sl::SelfTest(detail, cap);
}

// Exported for the loader: install/uninstall on demand, the counters, and the
// fail-closed proof (SlInstall() must refuse in a non-game process).
extern "C" __declspec(dllexport) int SlInstall() { return sl::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void SlUninstall() { sl::Uninstall(); }
extern "C" __declspec(dllexport) unsigned SlSites() { return sl::g_sites; }
extern "C" __declspec(dllexport) unsigned SlFixes() { return sl::g_fixes; }
extern "C" __declspec(dllexport) unsigned SlRefusals() { return sl::g_refusals; }
extern "C" __declspec(dllexport) int SlInstalled() { return sl::g_installed ? 1 : 0; }

// Exported for the static verifier's trace: builds the stub into the caller's buffer at
// the caller's address and reports its length, so the emitted bytes can be decoded and
// simulated without a game and without parsing C++.
extern "C" __declspec(dllexport) unsigned SlBuildStub(unsigned char* out, unsigned stubVa) {
    return sl::BuildStub(out, stubVa);
}

// Exported for the self-test host: the real handler on a synthetic copy (every guard,
// and the two-dword write), and the emitted bytes executed on this CPU.
extern "C" __declspec(dllexport) int SlRowFixSelfTest(unsigned* detail) {
    return sl::RowFixSelfTest(detail);
}

// Exercise race repair through the handler with a synthetic frame and table.
extern "C" __declspec(dllexport) int SlStartRaceSelfTest(unsigned* detail) {
    return sl::StartRaceSelfTest(detail);
}

extern "C" __declspec(dllexport) int SlStubExecSelfTest(unsigned* detail) {
    return sl::StubExecSelfTest(detail);
}

// The SECOND site's exports: the same shape, so the host drives the real handler and the
// real emitted bytes exactly as it does for the first site.
extern "C" __declspec(dllexport) int SlMatyFixSelfTest(unsigned* detail) {
    return sl::MatyFixSelfTest(detail);
}

extern "C" __declspec(dllexport) int SlMatyStubExecSelfTest(unsigned* detail) {
    return sl::MatyStubExecSelfTest(detail);
}

extern "C" __declspec(dllexport) int SlSoloNativeCensusSelfTest(unsigned* detail) {
    return sl::SoloNativeCensusSelfTest(detail);
}

extern "C" __declspec(dllexport) int SlSoloValidateStubSelfTest(unsigned* detail) {
    return sl::SoloValidateStubSelfTest(detail);
}

extern "C" __declspec(dllexport) int SlSoloValidateEligibilitySelfTest(unsigned* detail) {
    return sl::SoloValidateEligibilitySelfTest(detail);
}

extern "C" __declspec(dllexport) unsigned SlMatyBuildStub(unsigned char* out, unsigned stubVa) {
    return sl::BuildMatyStub(out, stubVa);
}

extern "C" __declspec(dllexport) unsigned SlSoloValidateBuildStub(unsigned char* out, unsigned stubVa) {
    return sl::BuildSoloValidateStub(out, stubVa);
}

// Counters, so the host can assert the acting path really ran (a check that silently
// stopped driving the handler cannot pass by leaving a detail code at 0).
extern "C" __declspec(dllexport) unsigned SlMatySites() { return sl::g_matySites; }
extern "C" __declspec(dllexport) unsigned SlMatyRepairs() { return sl::g_matyRepairs; }
extern "C" __declspec(dllexport) unsigned SlMatyNoneCount() { return sl::g_matyNone; }
extern "C" __declspec(dllexport) unsigned SlMatyRefusals() { return sl::g_matyRefused; }

// The self-test reports repair, already-valid and refusal counts, plus its
// seed so the same choice can be reproduced.
extern "C" __declspec(dllexport) unsigned SlRaceSites() { return sl::g_raceSites; }
extern "C" __declspec(dllexport) unsigned SlRaceRepairs() { return sl::g_raceRepairs; }
extern "C" __declspec(dllexport) unsigned SlRaceAlreadyOk() { return sl::g_raceAlreadyOk; }
extern "C" __declspec(dllexport) unsigned SlRaceRefusals() { return sl::g_raceRefused; }
extern "C" __declspec(dllexport) unsigned SlRaceReadbackBad() { return sl::g_raceReadbackBad; }
extern "C" __declspec(dllexport) unsigned SlRaceBytesWritten() { return sl::g_raceBytesWritten; }
extern "C" __declspec(dllexport) unsigned SlRaceSeed() { return sl::g_raceSeed; }
extern "C" __declspec(dllexport) unsigned SlRaceLastCount() { return sl::g_raceLastCount; }
extern "C" __declspec(dllexport) unsigned SlRaceLastRow(unsigned i) {
    return i < sl::kMaxRaceRows ? sl::g_raceLastRow[i] : 0xFFFFFFFFu;
}
extern "C" __declspec(dllexport) unsigned SlRaceLastId(unsigned i) {
    return i < sl::kMaxRaceRows ? sl::g_raceLastId[i] : 0xFFFFFFFFu;
}
extern "C" __declspec(dllexport) unsigned SlRaceLastOldRowId(unsigned i) {
    return i < sl::kMaxRaceRows ? sl::g_raceLastOldRowId[i] : 0xFFFFFFFFu;
}
extern "C" __declspec(dllexport) unsigned SlRaceLastOldFrameId(unsigned i) {
    return i < sl::kMaxRaceRows ? sl::g_raceLastOldFrameId[i] : 0xFFFFFFFFu;
}
extern "C" __declspec(dllexport) unsigned SlRaceRngNext() { return sl::NextRaceIndex(); }

#if defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLobbyStartSlots(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "lobby_start_slots_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLobbyStartSlots, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "lobby_start_slots_module_mismatch"};
    char flag[8] = {};
    if (GetEnvironmentVariableA("LSS_START_SLOTS_SELFTEST", flag, sizeof(flag)) > 0)
        return {ComponentState::SelfTestOnly, "lobby_start_slots_selftest_only"};
    if (sl::g_runtimeSiteAttempted)
        return {ComponentState::Failed, "lobby_start_slots_already_attempted"};
    if (sl::Install()) return {ComponentState::Ready, "lobby_start_slots_ready"};
    return {ComponentState::Failed, "lobby_start_slots_install_refused"};
}
ComponentStatus StopLobbyStartSlots() {
    // No existing path proves all six detours and in-flight calls are drained.
    if (sl::g_runtimeSiteAttempted || sl::g_stub || sl::g_matyStub ||
        sl::g_soloValidateStub || sl::g_hostRaceReaderStub ||
        sl::g_hostRaceRaceBeforeStub || sl::g_hostRaceRaceRestoreStub)
        return {ComponentState::Failed, "lobby_start_slots_quiescence_unproven"};
    return {ComponentState::Stopped, "lobby_start_slots_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        char flag[8];
        flag[0] = '\0';
        if (GetEnvironmentVariableA("LSS_START_SLOTS_SELFTEST", flag, sizeof(flag)) > 0) {
            char detail[160];
            int ok = sl::SelfTest(detail, sizeof(detail));
            sl::LogInit();
            sl::Log("SELFTEST %s detail=%s", ok ? "ok" : "FAILED", detail);
            return TRUE;
        }
        sl::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        sl::Uninstall();
    }
    return TRUE;
}
#endif
