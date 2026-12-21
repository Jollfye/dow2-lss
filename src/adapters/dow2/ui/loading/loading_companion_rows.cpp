// ===========================================================================
// Loading screen participant rows
// ===========================================================================
//
// WHAT PROBLEM THIS SOLVES. The Last Stand loading screen (`loading_map`) shows exactly
// ONE participant row - the host - because the engine's loading-row builder `0x004A183E`
// walks the GameInfo slot array and SKIPS slot types 7, 8, -1, 9, 0xA, **1** and **4**;
// the two AI companions are type 1, so no row is built for them by the native path.
//
// WHAT THIS MODULE DOES ABOUT IT. It patches FIVE bytes at `0x004A18DB` (the engine's own
// `mov eax,[esi]` + `cmp eax,7`) with a jump to a stub that re-executes exactly those two
// instructions and then ASKS THIS MODULE, ON EVERY HIT, whether this slot may be substituted:
//
//   * the stub calls `LpHitGate(&slot[i], EBX, [ebp+0xc])` - the slot pointer the engine itself
//     resolved at 0x004A18D4/0x004A18D9, the frame's FORM register, and THE GAMEINFO POINTER THE
//     HOOK'S OWN FRAME CARRIES (`[ebp+0xc]`, the pointer the loop tail reloads at 0x004A1985);
//   * the gate answers 1 only when BOTH hold: (a) that GameInfo is usable - readable, its slot
//     count inside 1..8, its slot-array pointer readable, and the type/index cells of every slot
//     the mask names committed - and (b) the slot's own INDEX (the engine's own `slot+0x98` read
//     at 0x004A1920, which is the engine's own field ESI points at) is one of the configured
//     party slots;
//   * on 1 the stub forces `eax = 0`; on 0 it puts back the type its own displaced `mov eax,[esi]`
//     read, restores the entry FLAGS, and jumps - the engine's own unmodified path. NOTHING is
//     written on either path.
//
// Validate GameInfo at hook time: installation can precede session creation,
// and the engine can replace that object on a session reset. Static image and
// byte guards run before patching; an unreadable or invalid hit takes the
// original engine path without changing a slot.
//
// From there the ENGINE does everything else itself, with its own code and its own data:
//
// The engine skip chain accepts the substituted type, then maps slot to row at
// 0x004A1914, stores the index at 0x004A1928, and shows the GFx object.
// The name formatter reads the real type from its by-value copy; site 2 handles
// the companion name. The engine then builds details and per-slot art.
// Slot-addressed instruction windows handle row creation, naming and identity.
// Final Stand also completes the local companion bars when those rows are built.
//
// Site 1 substitutes a permitted slot type for row creation. Site 2 selects
// the name arm by slot index at [ebp+0xA0]. The Final Stand row-builder tail
// stops the frozen local party's visible companion bars on the complete frame.
//
// Final Stand uses the native ally tint on companion widgets and leaves
// companion rows out of the movie's multiplayer progress update.
//
// These sites do not write GameInfo, slot, census, participant or arbiter
// state. Site 1 calls only its read-only gate, site 2 uses the native name-copy
// arm, and the completion site calls the native bar writer. Untracked slots retain the
// native path without an alternate-arm engine call.
//
// SLOT-ADDRESSED, NEVER TYPE-ADDRESSED - THE WHOLE POINT. Substituting the TYPE VALUE for
// every slot of type 1 or 4 would ALSO admit the five mission-internal computer rows (the
// setup is `1 Human / 7 Computers`, so five of the eight rows are mission NPCs) and the loading
// screen would list eight rows instead of three. The substitution is therefore keyed on the
// slot's INDEX, whose only source in this function is the byte range `0x004A18D4..0x004A18D9`:
// `call 0x00419F91` (GameInfo::GetPlayerAt) followed by `mov esi,eax`. 0x00419F91 computes its
// result as `[GameInfo+0x810] + ESI*0xA8`, so at the site ESI is `&slot[index]`, the loop
// counter is that index, and the slot's own index is the dword at `slot+0x98` - the very field
// the engine stores into `row+0x14` at 0x004A1928 and the field the mapper 0x004A0844 reads.
// TWO independent engine reads of that offset agree, which is why it is the slot index and not
// something else - and it is the field the runtime gate reads, through the engine's own ESI.
//
// ===========================================================================
// SECTION 1 - THE SITE, AND THE DISPLACEMENT/FLAGS ANALYSIS (from the real bytes)
// ===========================================================================
//
// Supported DOW2.exe image: SHA-256
// 4CE6423D3D97528A784EDE2A16BB9B671AAC221FDDE1FDDEE5BD060CFD38A50E,
// PE32/i386, image base 0x00400000, timestamp 0x57080767, size 0x01375000.
//
//  004a18c1  83 be 14 08 00 00 00   cmp dword ptr [esi+0x814], 0   ; gi->slotCount
//  004a18c8  0f 8e c9 00 00 00      jle 0x4a1997                  ; none -> done
//  004a18ce  8b 75 08               mov esi, [ebp+8]              ; i = 0
//  004a18d1  8b 7d 0c               mov edi, [ebp+0xc]            ; edi = GameInfo
//  004a18d4  e8 b8 86 f7 ff         call 0x419F91                 ; eax = &slot[i]
//  004a18d9  8b f0                  mov esi, eax                  ; ESI = &slot[i]
//  004a18db  8b 06                  mov eax, [esi]     <-- THE WINDOW STARTS HERE
//  004a18dd  83 f8 07               cmp eax, 7         <-- ... and ends here (5 bytes)
//  004a18e0  0f 84 9c 00 00 00      je 0x4a1982                   ; type 7   -> skip
//  004a18e6  83 f8 08               cmp eax, 8
//  004a18e9  0f 84 93 00 00 00      je 0x4a1982                   ; type 8   -> skip
//  004a18ef  83 f8 ff               cmp eax, -1
//  004a18f2  0f 84 8a 00 00 00      je 0x4a1982                   ; type -1  -> skip
//  004a18f8  83 f8 09               cmp eax, 9
//  004a18fb  0f 84 81 00 00 00      je 0x4a1982                   ; type 9   -> skip
//  004a1901  83 f8 0a               cmp eax, 0xa
//  004a1904  74 7c                  je 0x4a1982                   ; type 0xA -> skip
//  004a1906  83 f8 01               cmp eax, 1
//  004a1909  74 77                  je 0x4a1982                   ; type 1   -> skip
//  004a190b  83 f8 04               cmp eax, 4
//  004a190e  74 72                  je 0x4a1982                   ; type 4   -> skip
//  004a1910  8b ce                  mov ecx, esi                  ; ACCEPT: ecx = &slot[i]
//  004a1912  8b c7                  mov eax, edi                  ; eax = GameInfo
//  004a1914  e8 2b ef ff ff         call 0x4A0844                 ; row = map(gi, slot)
//  004a1919  6b c0 18               imul eax, eax, 0x18
//  004a191c  8d 7c 18 6c            lea edi, [eax+ebx+0x6c]       ; &rows[row]
//  004a1920  8b 86 98 00 00 00      mov eax, [esi+0x98]           ; THE SLOT INDEX
//  004a1926  8b 0f                  mov ecx, [edi]
//  004a1928  89 47 14               mov [edi+0x14], eax           ; row+0x14 = slot index
//  004a192b  b0 01                  mov al, 1
//  004a192d  e8 1e 3b 1e 00         call 0x685450                 ; SHOW the row's GFx object
//
// THE DISPLACEMENT. The two stolen instructions are five bytes and contain no relative
// transfer, so nothing has to be relocated: the stub re-executes them itself and jumps to the
// engine's own next instruction, 0x004A18E0. The window ends exactly on an instruction boundary
// (0x004A18DB + 5 == 0x004A18E0), which is what makes a five-byte hook possible at all - a
// `jmp rel32` is exactly five bytes.
//
// WHAT IS ACTUALLY LIVE AT 0x004A18E0, AND WHY THAT DECIDES THE DESIGN.
//
//   ESI - LIVE AND ESSENTIAL. `mov esi,eax` at 0x004A18D9 made it `&slot[i]`; the accept arm
//         reads it at 0x004A1910 (`mov ecx,esi`), 0x004A1920 (`mov eax,[esi+0x98]`) and
//         0x004A196E (`mov esi,[esi]`, the self-row marker test). NEVER written here.
//   EDI - LIVE. `mov edi,[ebp+0xc]` at 0x004A18D1 loaded the GameInfo pointer and 0x004A1912
//         (`mov eax,edi`) passes it to the mapper. NEVER written here.
//   EBX - LIVE, AND IT IS THE FORM POINTER. `lea edi,[ebx+0x6c]` at 0x004A18A2 (the row array)
//         and `lea edi,[eax+ebx+0x6c]` at 0x004A191C both address through it, and
//         `mov [ebx+0x148],eax` at 0x004A197C is the self-row marker. The stub passes it to the
//         gate (read-only) so the log can name the form and MEASURE its own `+0x174` field against
//         the GameInfo the frame carries. NEVER written here.
//   EBP - LIVE. The frame: `[ebp+0xc]` is THE GAMEINFO ARGUMENT (reloaded at 0x004A1985 and
//         compared against `+0x814` at 0x004A198B), and `[ebp-4]` is the SEH-scoped name buffer
//         (`mov [ebp-4],esp` at 0x004A193A). NEVER written.
//   *** `[ebp+8]` IS THE LOOP INDEX AT THE SITE, NOT THE FORM (measured from the bytes). ***
//         The loop head does `mov esi,[ebp+8]` (0x004A18CE) BEFORE calling GetPlayerAt, whose own
//         bytes take its arguments in registers (`mov eax,esi` / `add eax,[edi+0x810]`), and the
//         loop tail does `inc dword ptr [ebp+8]` (0x004A1982) and compares it with the slot count.
// The argument slot [ebp+8] is reused as the loop index, not a pointer.
// The form is in EBX; its +0x174 field must be addressed through EBX.
//   ESP - LIVE AND EXACT. `sub esp,0xA8` at 0x004A1932 is still in force when the name formatter
//         is called, so ESP is part of the state the continuation runs with. The stub's own
//         pushes are balanced before the jump, so ESP at 0x004A18E0 is bit-identical to vanilla.
//   EAX - **DEAD**. The continuation's first instruction is the `je` at 0x004A18E0, and EAX is
//         overwritten by the very next `cmp eax,8` on both the taken and the untaken path. THE
//         WHOLE HOOK LIVES IN THIS ONE REGISTER, and the substituted value (0) is one the
//         engine's own chain ACCEPTS - a value the engine already handles, never a fabricated row.
//   FLAGS - **DEAD, BUT RESTORED ANYWAY, AND THAT IS REQUIRED FOR CORRECTNESS**. Substituting
//         `eax = 0` changes ZF/SF/PF/CF/OF, and the engine's `je` at 0x004A18E0 would then take
//         the WRONG branch for a forced slot (straight to the skip arm). The stub therefore saves
//         the entry flags with `pushfd` and restores them with `popfd` AFTER the substitution, so
//         0x004A18E0 sees exactly the flags the displaced `cmp eax,7` produced - "7 is not equal"
//         - which is what makes the engine's own chain fall through to its accept arm. On the SKIP
//         path the same `popfd` restores those exact flags with EAX = the type, which is precisely
//         the state the engine would have had without this module.
//   EDX, ECX - **DEAD, AND THE TWO SCRATCH REGISTERS**. Nothing between the site and the next call
//         reads either: 0x004A18E0..0x004A190E are `cmp`/`je`, 0x004A1910 and 0x004A1912 write ECX
//         and EAX, and 0x004A1914 is a `call` whose callee (the mapper 0x004A0844) WRITES EDX
//         itself (`mov ecx,[ecx+0x98]`, then `cdq` on two of its three arms, and the
//         `and eax,0x80000001` machinery). The stub loads BOTH through the gate call (a `__cdecl`
//         call may clobber EAX/ECX/EDX), so it saves and restores EDX and ECX around it: the value
//         the engine would have seen at 0x004A18E0 is the value it does see.
//
// Every claim above is a claim about the bytes quoted above, not about a debugger session. The
// module's own self-test DECODES the emitted stub instruction by instruction on this CPU (any byte
// that does not fit the documented skeleton fails the check), DRIVES the gate the stub calls on a
// synthetic engine for every case, and drives it again on an unusable GameInfo to prove the skip and
// that nothing was written - so a revision that drifts from this layout, clobbers one of the live
// registers, or moves the GameInfo check back to install time fails the build instead of a match.
//
// ===========================================================================
// SECTION 2 - THE EMITTED STUB, byte for byte
// ===========================================================================
//
// The five-byte site jumps to a stub in an executable page; the offsets below
// define its replay and gate-call contract.
//
//   off  bytes              meaning
//    0   8b 06              mov eax,[esi]           ; displaced, re-executed VERBATIM
//    2   83 f8 07           cmp eax,7               ; displaced, re-executed VERBATIM
//    5   9c                 pushfd                  ; THE ENTRY FLAGS (this compare's), saved
//    6   52                 push edx                ; the first scratch register, saved
//    7   51                 push ecx                ; the second scratch register, saved
//    8   8b 55 0c           mov edx,[ebp+0xc]       ; edx = THE GAMEINFO THE FRAME CARRIES
//   11   52                 push edx                ; argument 2 (cdecl: the rightmost first)
//   12   53                 push ebx                ; argument 1 = the FORM pointer (READ only)
//   13   56                 push esi                ; argument 0 = &slot[i], the engine's own ESI
//   14   e8 <rel32>         call LpHitGate          ; EAX = 1 -> substitute ; 0 -> the engine's path
//   19   83 c4 0c           add esp,12              ; cdecl: the CALLER drops the three arguments
//   22   85 c0              test eax,eax
//   24   74 04              je +4                   ; NOT usable -> EAX = the engine's own type
//   26   33 c0              xor eax,eax             ; THE SUBSTITUTION (a register, never memory)
//   28   eb 02              jmp +2                  ; -> the epilogue
//   30   8b 06              mov eax,[esi]           ; EAX = the type the displaced load read
//   32   59                 pop ecx                 ; restore the second scratch register
//   33   5a                 pop edx                 ; restore the first scratch register
//   34   9d                 popfd                   ; restore the entry flags
//   35   e9 <rel32>         jmp 0x004A18E0          ; the engine's own continuation
//
// TOTAL 40 bytes. THREE PROPERTIES THIS LAYOUT IS CHOSEN FOR:
//
//   * THE ONLY ADDRESSES IT READS ARE `[esi]`, `[ebp+0xc]` AND (AS AN ARGUMENT) EBX. Nothing is
//     dereferenced through a pointer the module has not proved readable: the slot index, the
//     configured slot set, the GameInfo's usability and the log line are all decided by the gate in
//     C, where a page check is possible. A stub cannot call VirtualQuery, so it must never chase a
//     pointer - and this one chases none.
//   * THE VERDICT IS THE GATE'S, so a substitution cannot happen on a GameInfo the module has not
//     just proved usable. `je` falls through to `mov eax,[esi]` when it is not, which makes "the
//     engine's own unmodified path" two bytes of visible code rather than a promise: EAX = the type
//     `mov eax,[esi]` reads, and `popfd` puts back the flags the displaced `cmp eax,7` produced.
//   * `xor eax,eax` REMAINS THE ONLY THING THIS MODULE WRITES ANYWHERE, and it is a register.
//
// THE CALL'S ABI IS THE STUB'S OWN: `__cdecl`, three arguments pushed RIGHT TO LEFT - i.e.
// `LpHitGate(slotVa, formVa, giVa)` receiving ESI, EBX and `[ebp+0xc]` - and the CALLER drops them
// (`add esp,12`). It is a call to THIS MODULE (engine code is never called), and it is the hook
// path's only call. It may clobber EAX/ECX/EDX, which is why EDX and ECX are saved above and
// restored below; EBX/ESI/EDI/EBP are callee-saved, and the stub writes none of them.
//
// WHY THE GAMEINFO IS TAKEN FROM `[ebp+0xc]` AND NOT FROM A GLOBAL OR A FORM FIELD. The engine's
// own loop tail reloads the GameInfo pointer from exactly that argument slot before comparing it
// against the slot count, and the loop head hands the same slot to the mapper:
//
//   0x004A1982  ff 45 08             inc dword ptr [ebp+8]      ; THE LOOP INDEX (see section 1)
//   0x004A1985  8b 45 0c             mov eax, [ebp+0xc]         ; THE GAMEINFO, from the ARGUMENT
//   0x004A1988  8b 4d 08             mov ecx, [ebp+8]
//   0x004A198b  3b 88 14 08 00 00    cmp ecx, [eax+0x814]       ; gi->slotCount
//   0x004A18d1  8b 7d 0c             mov edi, [ebp+0xc]         ; ... and the mapper's GameInfo
//
// So the object the hook needs is the frame's OWN argument: no global-chain walk, no form
// dereference, and no value that had to exist before the front end created the session. The form's
// own `+0x174` field is MEASURED against it (the `form_gi=` field of the log line) rather than
// trusted - and `[ebp+8]` is never dereferenced, because at this site it is the loop index.
//
// WHERE `form+0x174` COMES FROM, AND WHAT IT IS NOW USED FOR. It is the field the module's own
// analysis names as the form's GameInfo (see section 1: EBX is the form at this site), and the gate
// therefore reads it - with a page guard - ONLY to report whether it agrees with the frame's own
// GameInfo argument (`form_gi=`). It is NOT a precondition and NOT a fallback: the argument the
// engine itself passes is the authority, because a field of an object that may not exist yet cannot
// be one.
//
// FormGameInfoOk validates the GameInfo argument at each hit. Requiring a live
// session at hook installation would reject startup before the object exists.
//
// ===========================================================================
// SECTION 2b - SITE 2, THE ROW'S NAME (`0x004A080D`, the formatter's ARM B)
// ===========================================================================
//
// SITE 2, `0x004A080D` - the name formatter `0x004A07D5`'s ARM B head. The formatter receives the
// whole 0xA8-byte GameInfo slot BY VALUE and dispatches on the COPY's type, so a companion (type 1)
// takes ARM B - the localised DIFFICULTY name - which is why both rows read `Easy Computer Player`.
// The slot copy's +0x98 index is at [ebp+0xA0] in the name formatter frame.
//
//   ARM A (OURS, 0x004A0817)     ff 75 0c | 57 | 56 | ff 15 94 7a f8 00 | 83 c4 0c
//     push [ebp+0xc] ; push edi ; push esi ; call [0x00F87A94] (= wcscpy_s) ; add esp,0xC
//   ARM B (NOT OURS, 0x004A080D) ff 75 34 | e8 e7 49 fc ff
//     push [ebp+0x34] ; call 0x004651FC                      (`ret 4`: IT pops the argument)
//   resume                       0x004A0815 `eb 0e` - a bare `jmp`, so the entry flags are DEAD and
//     no `pushfd` is needed here (site 1 needs one: its engine `je` READS the displaced flags)
//   live registers               ESI = the destination, EDI = 0x100, written by NEITHER arm
//
//   continuation both arms  0x004A1209: `add esi,0x18 ; dec [esp+0x10] ; jne` (EAX/ECX/EDX dead)
//
// ===========================================================================
// SECTION 3 - THE LOG, AND WHERE IT IS WRITTEN
// ===========================================================================
//
// The unified runtime owns optional logging. In the standalone comparison
// build, the module resolves its log beside the DLL and refuses a Steam path
// outside that module directory before creating or arming it.
//
// ONE LINE PER SUBSTITUTED SLOT:
//
//   LOADING_ROWS SUBSTITUTE slot=<i> type=<t> row_index=<n> substituted=0 slot=0x........
//               gameinfo=0x........ form=0x........ form_gi=<0|1|-> begin=0x........ end=0x........
//               mask=0x........
//
// `slot` is the slot index READ AT HIT TIME from the slot the engine's own ESI points at - the dword
// at `slot+0x98`, the field the engine itself reads at 0x004A1920 and the mapper reads; `type` is the
// type the engine's own `mov eax,[esi]` read (for a TRACKED slot that value is on the engine's own
// skip list, so it is reported exactly there); `row_index` is the row the engine's own mapper
// resolves for that slot as this module MODELS it from the mapper's own bytes (computed, not read:
// at the moment of substitution the row does not exist yet, and this module will not report a value
// it has not established). `substituted=0` is the value the engine's own skip chain will compare
// from the next instruction on. `gameinfo` is the pointer the HOOK'S OWN FRAME carried, which the
// gate has just proved usable; `form` is the frame's form register (EBX) and `form_gi` says whether
// that form's `+0x174` field held the same pointer (`-` = it could not be read: a measurement, not a
// refusal); `begin`/`end` are the stub's own page, so a reader can prove where the code that emitted
// the line lives; `mask` is the configured slot bitmask the gate applies.
//
// ONE LINE FOR THE RUNTIME SKIP, AND ONLY THE FIRST ONE:
//
//   LOADING_ROWS SKIP guard=form_gameinfo why=<sub-branch> slot=<i> hits=<n> skipped=<n>
//               (the configured product/row guard withheld the substitution: nothing is written
//               and the engine's own path is taken)
//
// Every further withheld substitution is COUNTED (`skipped=` in the report below) and not re-logged,
// because this path runs once per slot and a per-hit line would flood the file.
//
// THE HOOK PERFORMS NO FORMATTING OF ITS OWN: each per-slot line is RENDERED ONCE, at the first hit
// that substitutes that slot, from the LIVE GameInfo the gate has just validated - which is why its
// `slot=`, `type=`, `row_index=`, `gameinfo=` and `form=` fields are runtime values and not guesses
// made at install time (at install there is no session yet: that is exactly why this guard moved
// here). Every later hit appends an ALREADY-RENDERED string, allocates nothing and calls no engine
// function. Its only call is this module's own `LpHitGate`, and the log write itself is serialised
// with a critical section, because the engine's builder and its draw pass can be different threads.
//
// ===========================================================================
// SECTION 4 - THE CONFIG CARRIER (opt-in, compiled default OFF)
// ===========================================================================
//
//       [loading_rows]
//       enable=0        ; THE MODULE. 0 = nothing is read, patched or allocated.
//       slots=1,2       ; WHICH GameInfo slots are party slots, BY INDEX.
//
// The file is read ONCE, at install, at most `kConfigReadMax` = 4095 bytes, resolved from this
// module's own file name through the workspace marker `\dow2-last-stand\`. Nothing on the hook
// path touches the disk, and NO runtime code ever writes the carrier: the only writer in this
// source is the self-test's own `WriteConfigAt`, and it targets a scratch file beside the
// production one.
//
// A missing, unreadable, or invalid enable value defaults to 0. Disabled installs
// allocate no page and install no hook or patch.
// slots accepts one to eight indices in 0..7. A malformed slots value retains
// the default mask; a malformed enable value aborts the file. The parser reads
// at most 4095 bytes, so the relevant section must fit within that bound.
//
// ===========================================================================
// SECTION 5 - THE GUARDS, AND WHERE EACH ONE RUNS (each named in the log)
// ===========================================================================
//
// Install-time checks validate signatures, page state and patchability before
// writes; site patchability uses a VirtualProtect round trip. Stub and site bytes
// are read back after they are written. At hit time, G4 validates the GameInfo
// from the hook frame and gates only the substitution.
//   G1  image_sha256        [INSTALL] the running image is the analysed build: PE32/i386, base
//                           0x00400000, TimeDateStamp 0x57080767, SizeOfImage 0x01375000, AND the
//                           SHA-256 of the main module's file == 4CE6423D...A50E. Any mismatch ->
//                           NEVER INSTALL. (In a process that is not the analysed image the module
//                           DISABLES itself by name before the plan runs.)
//   G2  site_signature      [INSTALL] every byte this module rests on: the 5 stolen bytes at
//                           0x004A18DB; the two resume bytes at 0x004A18E0; the whole skip chain
//                           (`cmp eax,V` + `je 0x004A1982` for V = 7, 8, -1, 9, 0xA, 1, 4); the three
//                           instructions that make ESI the slot pointer and the index readable
//                           (0x004A18D4, 0x004A18D9, 0x004A1920); the accept arm's `mov ecx,esi`,
//                           mapper call, `mov [edi+0x14],eax` and `call 0x00685450`; the
//                           name/detail/art calls; the loop tail and its count compare; the name
//                           formatter's type-0 arm; and the module's OWN emitted stub bytes with
//                           both of their rel32 fields (the gate call and the resume jump). At run
//                           time the 5 site bytes are re-checked before anything is written, and
//                           again after the write to prove the patch took.
//   G3  slot_mask           [INSTALL] the configured mask is non-zero, every bit is inside 0..7, and
//                           there are no more than kSlotsMax of them - and the same set is what
//                           `LpHitGate()` applies at every hit, so a slot that is not configured is
//                           never substituted.
//   G4  form_gameinfo       [HIT TIME] the GameInfo the hook's own frame carries (`[ebp+0xc]`) is
//                           readable; its slot count is inside 1..8; its slot array pointer is
//                           readable; and the type and index fields of EVERY slot the mask names are
//                           committed. Evaluated ONLY when the slot is one the mask names, i.e.
//                           exactly when a substitution is about to happen; a failure WITHHOLDS the
//                           substitution (one named `SKIP` line, a counted `skipped=`) and leaves
//                           the engine path untouched. GameInfo is validated at hit time
//                           because it may be absent during installation.
//   G5  observed            [UNLOAD] (a REPORT, not a refusal) which tracked slots were actually
//                           substituted, reconciled against the configured set, with the number of
//                           withheld substitutions and the reason for them. A tracked slot the
//                           engine never offered is NAMED rather than assumed, and a substitution
//                           for a slot that was NOT configured would be reported - it cannot
//                           happen, because the gate applies the configured set itself.
//
// THE STATIC GUARDS ARE EVALUATED IN `Install()` BEFORE THE FIRST BYTE IS WRITTEN; nothing is
// written until every one of them has passed (plan-then-commit), a refusal prints the guard name AND
// its sub-branch (`why=`), and `Uninstall()` puts the original five bytes back and PROVES it by
// reading them. THE RUNTIME GUARD (G4) CANNOT VIOLATE THAT PROPERTY, because it runs after the patch
// is in place by definition: what it gates is the substitution, and when it fails the module behaves
// exactly as if it were not installed - EAX and the flags are the values the displaced instructions
// produced, one named `SKIP` line is written, and no game memory is touched.
//
// ===========================================================================
// SECTION 6 - WHAT THIS MODULE DOES NOT DO
// ===========================================================================
//
// Site 1 uses no thread, timer, sleep, message loop, console, window or engine
// call. Its gate reads guarded state and writes only module state and diagnostics.
// It does not write GameInfo, slot, mission, session or arbiter memory; its code
// writes are confined to its stub page and hook site. The engine builds rows.

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wincrypt.h>
#include "../../../../bootstrap/verification/supported_game.h"
#if defined(LSS_FINAL_STAND_RUNTIME)
#include <limits.h>
#include <wchar.h>
#include "loading_companion_presentation.h"
#if !defined(LSS_UNIFIED_RUNTIME)
#error LSS_FINAL_STAND_RUNTIME requires LSS_UNIFIED_RUNTIME
#endif
#else
#include "../../runtime/game_image/product_session_gate.h"
#endif
#include "native_host_profile_identity.h"
#if defined(LSS_UNIFIED_RUNTIME) && !defined(LSS_FINAL_STAND_RUNTIME)
#include "../../../../variants/lss/hero_selection/preview/lss_hero_preview.h"
#endif
#if defined(LSS_UNIFIED_RUNTIME)
#include "../../runtime/game_image/verified_game_image.h"
#if !defined(LSS_FINAL_STAND_RUNTIME)
#include "../../runtime/services/diagnostics_sink.h"
#endif
#endif

// Provide the platform CryptoAPI constants when the target headers omit them.
#ifndef CALG_SHA_256
#define CALG_SHA_256 0x0000800Cu
#endif
#ifndef PROV_RSA_AES
#define PROV_RSA_AES 24u
#endif

namespace lp {

// ===========================================================================
// 1. the pinned build, the site, and every constant the checks depend on
// ===========================================================================
const unsigned kImageBase     = 0x00400000u;
const unsigned kTimeDateStamp = 0x57080767u;
const unsigned kSizeOfImage   = 0x01375000u;
const unsigned kMachineI386   = 0x014Cu;

const char* const kExeSha256 = LSS_SUPPORTED_GAME_SHA256;
const unsigned kSha256HexLen = 64u;

// --- THE PATCH WINDOW: FIVE bytes at 0x004A18DB, inside the row builder 0x004A183E ---
const unsigned kSiteVa    = 0x004A18DBu;   // mov eax,[esi]
const unsigned kSiteSteal = 5u;
const unsigned char kSiteBytes[kSiteSteal] = { 0x8B, 0x06, 0x83, 0xF8, 0x07 };
const unsigned kResumeVa  = 0x004A18E0u;   // the engine's own next instruction (the `je`)
// The stolen window ends at the next engine instruction. Pin that instruction's
// leading 0F 84 bytes separately; SiteBytesMatch covers the stolen bytes.
const unsigned char kResumeBytes[2] = { 0x0F, 0x84 };

// The builder, and every instruction the analysis in section 1 rests on.
const unsigned kBuilderVa        = 0x004A183Eu;
const unsigned kGetPlayerAtVa    = 0x00419F91u;   // GameInfo::GetPlayerAt(gi, i)
const unsigned kGetSlotCallVa    = 0x004A18D4u;   // call 0x00419F91
const unsigned char kGetSlotCallBytes[5] = { 0xE8, 0xB8, 0x86, 0xF7, 0xFF };
const unsigned kEsiIsSlotVa      = 0x004A18D9u;   // mov esi,eax
const unsigned char kEsiIsSlotBytes[2] = { 0x8B, 0xF0 };
const unsigned kSkipArmVa        = 0x004A1982u;   // inc dword ptr [ebp+8]
const unsigned kAcceptEcxVa      = 0x004A1910u;   // mov ecx,esi
const unsigned char kAcceptEcxBytes[2] = { 0x8B, 0xCE };
const unsigned kMapperCallVa     = 0x004A1914u;   // call 0x004A0844
const unsigned char kMapperCallBytes[5] = { 0xE8, 0x2B, 0xEF, 0xFF, 0xFF };
const unsigned kMapperVa         = 0x004A0844u;
const unsigned kSlotIndexLoadVa  = 0x004A1920u;   // mov eax,[esi+0x98]
const unsigned char kSlotIndexLoadBytes[6] = { 0x8B, 0x86, 0x98, 0x00, 0x00, 0x00 };
const unsigned kRowSlotStoreVa   = 0x004A1928u;   // mov [edi+0x14],eax
const unsigned char kRowSlotStoreBytes[3] = { 0x89, 0x47, 0x14 };
const unsigned kRowShowVa        = 0x004A192Du;   // call 0x00685450 (AL = 1)
const unsigned char kRowShowBytes[5] = { 0xE8, 0x1E, 0x3B, 0x1E, 0x00 };
const unsigned kRowShowFnVa      = 0x00685450u;
const unsigned kRowNameCallVa    = 0x004A194Fu;   // call 0x004A07D5
const unsigned char kRowNameCallBytes[5] = { 0xE8, 0x81, 0xEE, 0xFF, 0xFF };
const unsigned kRowNameFnVa      = 0x004A07D5u;
const unsigned kRowNameType0Va   = 0x004A0817u;   // the TYPE-0 ARM: `push [ebp+0xc]`
const unsigned char kRowNameType0Bytes[6] = { 0xFF, 0x75, 0x0C, 0x57, 0x56, 0xFF };
const unsigned kRowDetailsVa     = 0x004A1961u;   // call 0x004A064F
const unsigned char kRowDetailsBytes[5] = { 0xE8, 0xE9, 0xEC, 0xFF, 0xFF };
const unsigned kRowDetailsFnVa   = 0x004A064Fu;
const unsigned kRowArtVa         = 0x004A1969u;   // call 0x004A03C4
const unsigned char kRowArtBytes[5] = { 0xE8, 0x56, 0xEA, 0xFF, 0xFF };
const unsigned kRowArtFnVa       = 0x004A03C4u;
// Site 4 changes only ESI for the loading-card detail renderer. The slot+0x1C
// identity selects the type-7 heroPBG group; match identity and GameInfo are untouched.
const unsigned kHostCardSiteVa = 0x004A06A2u;
const unsigned kHostCardSiteSteal = 6u;            // two complete MOVs, ends at 0x004A06A8
const unsigned char kHostCardSiteBytes[kHostCardSiteSteal] = {
    0x8B, 0x45, 0x08, 0x8B, 0x70, 0x1C
};
const unsigned kHostCardResumeVa = 0x004A06A8u;
const unsigned char kHostCardResumeBytes[3] = { 0x8B, 0x41, 0x08 };
const unsigned kHostCardRangeCheckVa = 0x004A06B8u; // cmp esi,eax before selecting the group entry
const unsigned char kHostCardRangeCheckBytes[4] = { 0x3B, 0xF0, 0x73, 0x54 };
const unsigned kHostSelectionGlobalVa = 0x0133567Cu; // same native selector sampled by GameState/start slots
const unsigned kHostSelectionManagerValidOffset = 0x0Cu;
const unsigned kHostSelectionManagerContainerOffset = 0x10u;
const unsigned kHostSelectionContainerSelectedOffset = 0x0Cu;
const unsigned kHostSelectionCatalogueBeginOffset = 0x00u;
const unsigned kHostSelectionCatalogueEndOffset = 0x04u;
const unsigned kHostSelectionCatalogueStride = 4u;
const unsigned kHostSelectionCatalogueCount = 8u;  // measured native Last Stand hero roster
const unsigned kLoopTailVa       = 0x004A1985u;   // mov eax,[ebp+0xc]
const unsigned char kLoopTailBytes[3] = { 0x8B, 0x45, 0x0C };
const unsigned kLoopCountCmpVa   = 0x004A198Bu;   // cmp ecx,[eax+0x814]
const unsigned char kLoopCountCmpBytes[6] = { 0x3B, 0x88, 0x14, 0x08, 0x00, 0x00 };

// The skip chain, as the engine's own instruction pairs. Each entry is checked byte for byte, so
// a re-ordered, widened or shortened chain refuses the install by name.
struct SkipPart { unsigned va; unsigned char bytes[6]; unsigned len; int value; };
const SkipPart kSkipParts[] = {
    { 0x004A18DDu, { 0x83, 0xF8, 0x07 },                   3,  7 },
    { 0x004A18E0u, { 0x0F, 0x84, 0x9C, 0x00, 0x00, 0x00 }, 6,  7 },
    { 0x004A18E6u, { 0x83, 0xF8, 0x08 },                   3,  8 },
    { 0x004A18E9u, { 0x0F, 0x84, 0x93, 0x00, 0x00, 0x00 }, 6,  8 },
    { 0x004A18EFu, { 0x83, 0xF8, 0xFF },                   3, -1 },
    { 0x004A18F2u, { 0x0F, 0x84, 0x8A, 0x00, 0x00, 0x00 }, 6, -1 },
    { 0x004A18F8u, { 0x83, 0xF8, 0x09 },                   3,  9 },
    { 0x004A18FBu, { 0x0F, 0x84, 0x81, 0x00, 0x00, 0x00 }, 6,  9 },
    { 0x004A1901u, { 0x83, 0xF8, 0x0A },                   3, 0xA },
    { 0x004A1904u, { 0x74, 0x7C },                         2, 0xA },
    { 0x004A1906u, { 0x83, 0xF8, 0x01 },                   3,  1 },
    { 0x004A1909u, { 0x74, 0x77 },                         2,  1 },
    { 0x004A190Bu, { 0x83, 0xF8, 0x04 },                   3,  4 },
    { 0x004A190Eu, { 0x74, 0x72 },                         2,  4 }
};
const unsigned kSkipPartCount = sizeof(kSkipParts) / sizeof(kSkipParts[0]);

// The slot stride is 0xA8; [gi+0x810] is the array base and [gi+0x814]
// is the count, as used by the native accessor and row builder.
const unsigned kGiSlotArray    = 0x810u;
const unsigned kGiSlotCount    = 0x814u;
const unsigned kGiGlobalChain  = 0x01335A78u;   // *(0x01335A78) + 0x118 == GameInfo
const unsigned kGiGlobalOffset = 0x118u;
const unsigned kGiMirrorField  = 0xD98u;        // the mapper's mirrored-table switch
const unsigned kSlotStride     = 0xA8u;
const unsigned kSlotType       = 0x00u;
const unsigned kSlotIndex      = 0x98u;         // dword, THE SLOT INDEX
const unsigned kSlotIndexMax   = 7u;            // Last Stand's party slots are 0..7
const unsigned kSlotCountMax   = 8u;            // the engine's own eight-row table

// The form's own field the builder reloads the GameInfo pointer from (section 2).
const unsigned kFormGameInfoField = 0x174u;

// Each extra site checks its native instruction windows before any site is patched.
//
// --- SITE 2: the name formatter's ARM B at 0x004A080D ------------------------
const unsigned kNameSiteVa    = 0x004A080Du;   // ARM B: `push [ebp+0x34]`
const unsigned kNameSiteSteal = 5u;            // the window ends mid-`call`, at 0x004A0812
const unsigned char kNameSiteBytes[5] = { 0xFF, 0x75, 0x34, 0xE8, 0xE7 };
const unsigned kNameResumeVa  = 0x004A0815u;   // the engine's own next instruction (`jmp 0x4A0825`)
const unsigned char kNameResumeBytes[2] = { 0xEB, 0x0E };
const unsigned kNameFnVa      = 0x004A07D5u;   // the formatter itself (site 1 already pins its call)
const unsigned kNameDispatchVa = 0x004A07EAu;  // `mov eax,[ebp+8] ; test ; je 0x4A0817 ; cmp 1 ; je`
const unsigned char kNameDispatchBytes[12] = { 0x8B, 0x45, 0x08, 0x85, 0xC0, 0x74, 0x26,
                                               0x83, 0xF8, 0x01, 0x74, 0x17 };
const unsigned kNameArgHeadVa = 0x004A07E2u;   // `mov edi,ecx ; mov esi,edx` - THE TWO LIVE REGISTERS
const unsigned char kNameArgHeadBytes[4] = { 0x8B, 0xF9, 0x8B, 0xF2 };
const unsigned kNameArmAVa    = 0x004A0817u;   // the semantic target: the engine's own copy of slot+0x04
const unsigned char kNameArmABytes[14] = { 0xFF, 0x75, 0x0C, 0x57, 0x56, 0xFF, 0x15,
                                           0x94, 0x7A, 0xF8, 0x00, 0x83, 0xC4, 0x0C };
const unsigned kNameCopyFnIatVa = 0x00F87A94u; // = MSVCR80.dll!wcscpy_s (the operand inside ARM A)
const unsigned kNameArmCVa    = 0x004A0807u;   // the empty-string arm (negative and >5 types)
const unsigned char kNameArmCBytes[6] = { 0x66, 0x83, 0x26, 0x00, 0xEB, 0x18 };
const unsigned kNameEpilogueVa = 0x004A0825u;  // the shared epilogue ARM B jumps into
const unsigned char kNameEpilogueBytes[4] = { 0x83, 0x4D, 0xFC, 0xFF };
const unsigned kNameRetVa     = 0x004A0841u;   // `ret 0xA8`: the by-value contract
const unsigned char kNameRetBytes[3] = { 0xC2, 0xA8, 0x00 };
// ... and WHY the copy carries the slot index at +0x98: the copy ctor's own store, plus the call
// site that hands it the live slot. `[ebp+8]` of the FORMATTER is the copy base, so the index is at
// `[ebp+0xA0]` - the address the stub's gate reads.
const unsigned kCopyCtorIndexVa = 0x0040E04Cu;
const unsigned char kCopyCtorIndexBytes[12] = { 0x8B, 0x88, 0x98, 0x00, 0x00, 0x00,
                                                0x89, 0x8B, 0x98, 0x00, 0x00, 0x00 };
// THE SAME CTOR'S FIRST STORE, and the reason G8 can read the copy's PARTICIPANT KIND at `+0x00`:
//
//   0040dfc3  8b 5d 08   mov ebx,[ebp+8]     ; ebx = DESTINATION (the by-value copy)
//   0040dfc6  56         push esi
//   0040dfc7  8b 75 0c   mov esi,[ebp+0xc]   ; esi = SOURCE (the live slot)
//   0040dfca  8b 06      mov eax,[esi]       ; the SOURCE's +0x00 = playerType / THE PARTICIPANT KIND
//   0040dfcc  89 03      mov [ebx],eax       ; ... straight into the DESTINATION's +0x00
//
// so `copy+0x00` is the live slot's kind, byte for byte - `[ebp+0x08]` of the formatter's frame.
// Two engine stores at this one ctor (`+0x00` here, `+0x98` at 0x0040E04C) are what make BOTH of
// site 2's reads facts about the engine's own bytes rather than assumptions about its layout.
const unsigned kCopyCtorTypeVa = 0x0040DFC3u;
const unsigned char kCopyCtorTypeBytes[10] = { 0x8B, 0x5D, 0x08, 0x56, 0x8B, 0x75, 0x0C, 0x8B,
                                               0x06, 0x89 };
const unsigned kCopySiteVa    = 0x004A1932u;
const unsigned char kCopySiteBytes[18] = { 0x81, 0xEC, 0xA8, 0x00, 0x00, 0x00, 0x8B, 0xC4, 0x89,
                                           0x65, 0xFC, 0x56, 0x50, 0xE8, 0x74, 0xC6, 0xF6, 0xFF };
const unsigned kLocalizerVa   = 0x004651FCu;   // the difficulty-name localiser ARM B calls
const unsigned kLocalizerRetVa = 0x004652ECu;  // `ret 4`: IT pops its own argument
const unsigned char kLocalizerRetBytes[3] = { 0xC2, 0x04, 0x00 };
// The copy layout, as offsets INTO THE FORMATTER'S FRAME (`[ebp+8]` is the copy's +0x00).
const unsigned kSlotCopyBase    = 0x08u;
const unsigned kSlotCopyType    = kSlotCopyBase + kSlotType;    // 0x08
const unsigned kSlotCopyName    = kSlotCopyBase + 0x04u;        // 0x0C
const unsigned kSlotCopyDiff    = kSlotCopyBase + 0x2Cu;        // 0x34
const unsigned kSlotCopyIndex   = kSlotCopyBase + kSlotIndex;   // 0xA0  <-- THE TRACKED TEST

// THE SITES LIVE IN ONE TABLE (`g_extra`, section 10b), so a further site is a row plus its handler -
// not another plan/commit/restore/unload path. These bounds size that table's arrays.
#if defined(LSS_FINAL_STAND_RUNTIME)
const unsigned kExtraSiteCount = 4u;          // name, identity, completion and online progress display
#else
const unsigned kExtraSiteCount = 2u;          // name and host card identity
#endif
const unsigned kSiteStubMax    = 64u;         // a site's emitted stub never exceeds this
const unsigned kSiteStealMax   = 8u;          // ... and its stolen window never exceeds this

// --- the emitted stub --------------------------------------------------------
// The 40-byte stub saves state, calls the gate, substitutes or replays the
// native type, restores state and jumps to 0x004A18E0. Only the call and jump
// addresses are patched into its emitted image.
const unsigned kStubLen       = 40u;
const unsigned kStubEntryVa   = 0x004A18DBu;   // the address the stub is BUILT for
const unsigned kStubCallVa    = 14u;           // the `call rel32` opcode (into LpHitGate)
const unsigned kStubCallOff   = 15u;           // ... and its rel32
const unsigned kStubJumpVa    = 35u;           // the `jmp rel32` opcode (to 0x004A18E0)
const unsigned kStubJumpOff   = 36u;           // ... and its rel32
const unsigned kStubArgBytes  = 12u;           // the three __cdecl arguments the CALLER drops

// SITES 2 AND 4 have their own emitted stubs, their own pages and their own offset tables. Nothing
// is shared with site 1's 40-byte record except the discipline: each site's stub is emitted by its
// own function, decoded by its own self-test block and pinned by its own verifier checks - so a
// change to one site cannot silently move another.
const unsigned kNameStubLen          = 49u;
const unsigned kNameStubCallVa       = 3u;    // `call rel32` -> LpNameGate
const unsigned kNameStubArmAVa       = 17u;   // the engine's ARM A, verbatim, inside the stub
const unsigned kNameStubArmAJumpVa   = 31u;   // `jmp rel32` -> 0x004A0815 (the OURS arm)
const unsigned kNameStubArmBVa       = 36u;   // the engine's ARM B replay
const unsigned kNameStubLocalizerCallVa = 39u;// `call rel32` -> 0x004651FC
const unsigned kNameStubArmBJumpVa   = 44u;   // `jmp rel32` -> 0x004A0815 (the replayed ARM B)
const unsigned kNameStubArgBytes     = 4u;    // the ONE __cdecl argument the CALLER drops
const unsigned kHostCardStubLen      = 31u;
const unsigned kHostCardStubCallVa   = 12u;   // call LpHostCardIdentity
const unsigned kHostCardStubJumpVa   = 26u;   // jump to the detail renderer's original range check

// --- the config carrier ------------------------------------------------------
const char* const kConfigRelPath    = "lss\\loading_rows_config.ini";
const char* const kConfigSection    = "loading_rows";
const char* const kConfigKey        = "enable";
const char* const kConfigKeySlots   = "slots";
const char* const kTestConfigLeaf   = "loading_rows_config_selftest.ini";
const unsigned    kConfigReadMax    = 4095u;   // at most 4095 bytes, ever
const unsigned    kEnableDefault    = 0u;      // COMPILED DEFAULT: OFF
const char* const kSlotsDefaultText = "1,2";   // the two companion slots
const unsigned    kSlotsMax         = 8u;      // at most this many entries in the list
const unsigned    kSlotsListMax     = 96u;     // a longer spelling is malformed
// `slots=1,2` as a bitmask: bit i = "slot i is a party slot".
const unsigned    kTrackedMaskDefault = (1u << 1) | (1u << 2);

// Participant-kind guard: slot indices alone do not establish ownership.
// The site 1 slot and site 2 by-value slot copy both carry playerType at +0x00.
// The guard allows only types 0 (local human) and 1 (local spare/companion).
// Type 2 is local AI but is outside this module's allow-list; 3, 4 and 5 are
// remote participants, 7 is empty, 8 is closed, and other values are refused.
// This is an allow-list, not an identity test or a bit-field ownership test.
// Refusal preserves the engine path so a remote row is never relabeled.
const unsigned kKindLocalParticipantMax = 1u;   // 0 = the host row, 1 = the companion rows
#if defined(LSS_FINAL_STAND_RUNTIME)
constexpr unsigned kLocalCompanionKind = kKindLocalParticipantMax;
static lss::dow2::ReadLocalLoadingParticipant g_readLocalLoadingParticipant = nullptr;
#endif
// The contradicted owner-bit mask, kept for the record and for the verifier's own pin so the model
// above cannot drift back into the code unnoticed. It is NOT part of the predicate.
const unsigned kKindOwnerBits  = 3u;
// The two named directions a refusal can take, one per SITE, because they read the kind from two
// different objects: site 1 from the LIVE slot the engine's own ESI points at, site 2 from the
// BY-VALUE COPY the formatter owns. The REFUSED KIND is appended to the name (`..._3`), so the log
// line and `LpKindWhy()` state the actual value and not only the direction - measured while this
// guard was written: the module records the FIRST refusal's reason once and counts the rest, so a
// fixed reason string could not be checked per case (detail 2862).
const char* const kWhyKindLive = "participant_not_local";
const char* const kWhyKindCopy = "copy_participant_not_local";

// ===========================================================================
// 2. the guard codes: every refusal names itself in the log AND in a counter
// ===========================================================================
enum LpGuard {
    kLpOk = 0,
    kGuardImageSha256,     // G1
    kGuardSiteSignature,   // G2
    kGuardSlotMask,        // G3
    kGuardFormGameInfo,    // G4
    kGuardObserved,        // G5 (a reconciliation report; never a failed install)
    kGuardRangeChecked,    // a pointer/span that is not committed/readable
    kGuardNoPartialWrite,  // a refusal that had to discard an already-planned write
    // SITES 2 AND 3's OWN RUNTIME GUARDS. The STATIC half of both sites is
    // `site_signature`/`range_checked` with a site-qualified `why=` (the vocabulary EXTENDS, it is
    // never bypassed); these two name the HIT-TIME identity test each new site performs, exactly as
    // `form_gameinfo` names site 1's.
    kGuardNameSlotCopy,    // G7: the by-value slot copy the NAME formatter owns ([ebp+0xA0])
    // G8 checks the participant kind as well as the configured slot index, so a
    // remote player occupying the same index keeps the engine's own row text.
    kGuardParticipantKind, // G8
};

const char* GuardName(int g) {
    switch (g) {
    case kLpOk:                return "ok";
    case kGuardImageSha256:    return "image_sha256";
    case kGuardSiteSignature:  return "site_signature";
    case kGuardSlotMask:       return "slot_mask";
    case kGuardFormGameInfo:   return "form_gameinfo";
    case kGuardObserved:       return "observed";
    case kGuardRangeChecked:   return "range_checked";
    case kGuardNoPartialWrite: return "no_partial_write";
    case kGuardNameSlotCopy:   return "name_slot_copy";
    case kGuardParticipantKind: return "participant_kind";
    default:                   return "unknown";
    }
}

// ===========================================================================
// 3. logging (plain text; the module's OWN directory is the one Steam path it may use)
// ===========================================================================
char g_logPath[MAX_PATH];
bool g_logged = false;
bool g_logEnabled = true;
CRITICAL_SECTION g_logLock;
bool g_logLockReady = false;
unsigned g_logOwnDirSteam = 0u;   // the ONE acceptance below fired for the path this module armed

// Standalone logging may use a Steam path only within this module's own
// directory. Refuse other Steam paths before creating or arming a log.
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

void LogRaw(const char* line);

void LogInit() {
#if defined(LSS_UNIFIED_RUNTIME)
    // The lock also protects renderer/counter state and is not a log option.
    if (!g_logLockReady) {
        InitializeCriticalSection(&g_logLock);
        g_logLockReady = true;
    }
    return;
#else
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&LogInit, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return;
    char* slash = dll;
    for (char* p = dll; *p; ++p) if (*p == '\\') slash = p;
    *slash = '\0';
    // THE BOUNDARY, IN CODE: a log inside a Steam installation is refused outright.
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
    if (!g_logLockReady) {
        InitializeCriticalSection(&g_logLock);
        g_logLockReady = true;
    }
    wsprintfA(g_logPath, "%s\\loading_rows_logs", dll);
    CreateDirectoryA(g_logPath, 0);
    char file[MAX_PATH];
    wsprintfA(file, "%s\\loading_rows-%lu.log", g_logPath, (unsigned long)GetCurrentProcessId());
    lstrcpynA(g_logPath, file, sizeof(g_logPath));
    g_logged = true;
#endif
}

// Diagnostics use a bounded 1024-byte formatter.
#if defined(LSS_UNIFIED_RUNTIME)
#if defined(LSS_FINAL_STAND_RUNTIME)
constexpr bool RuntimeLogsEnabled() { return false; }
void LogToRuntime(const char*, ...) {}
#else
bool RuntimeLogsEnabled() { return lss::runtime::LastStandDiagnostics().ShouldLog(); }

void LogToRuntime(const char* fmt, ...) {
    char line[1024u];
    va_list ap;
    va_start(ap, fmt);
    const int length = _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (length < 0 || (unsigned)length >= sizeof(line)) return;
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LoadingCompanionRows,
        line, (unsigned)length);
}
#endif
#define Log(...) do { if (RuntimeLogsEnabled()) LogToRuntime(__VA_ARGS__); } while (0)
#else
void Log(const char* fmt, ...) {
    if (!g_logged || !g_logPath[0]) return;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line) - 1u, fmt, ap);
    va_end(ap);
    line[sizeof(line) - 1u] = '\0';
    LogRaw(line);
}
#endif

// The hook's own writer: an ALREADY RENDERED line, no formatting at all. Serialised, because the
// engine's row builder and its draw pass can run on different threads, and one WriteFile per line
// so a line can never interleave with another.
void LogRaw(const char* line) {
#if defined(LSS_FINAL_STAND_RUNTIME)
    (void)line;
#elif defined(LSS_UNIFIED_RUNTIME)
    if (!line || !g_logEnabled || !RuntimeLogsEnabled()) return;
    const unsigned length = (unsigned)lstrlenA(line);
    lss::runtime::LastStandDiagnostics().TryWriteLine(
        lss::runtime::DiagnosticChannel::Log, lss::runtime::ComponentId::LoadingCompanionRows,
        line, length);
#else
    if (!g_logEnabled) return;
    if (!g_logged || !g_logPath[0] || !line) return;
    if (g_logLockReady) EnterCriticalSection(&g_logLock);
    HANDLE h = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ, 0, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD wrote = 0;
        SetFilePointer(h, 0, 0, FILE_END);
        WriteFile(h, line, lstrlenA(line), &wrote, 0);
        WriteFile(h, "\r\n", 2, &wrote, 0);
        CloseHandle(h);
    }
    if (g_logLockReady) LeaveCriticalSection(&g_logLock);
#endif
}

// ===========================================================================
// 4. tiny helpers (never read an address whose page is not committed)
// ===========================================================================
// The readers are the ONLY places this module touches an address it did not allocate, so each one is
// GUARDED by the virtual-memory map: an uncommitted page is a MISSING measurement, never a zero,
// never a fault, and never an exception handler (this project's modules are built with MinGW, which
// has no `__try`/`__except`; a page check is also honest about WHICH page was not there).
bool PageReadable(unsigned va, unsigned len) {
    return lss::dow2::LoadingRangeReadable(va, len);
}

bool BytesMatch(unsigned va, const unsigned char* want, unsigned len) {
    if (!va || !want || !len) return false;
    if (!PageReadable(va, len)) return false;
    const unsigned char* p = (const unsigned char*)(ULONG_PTR)va;
    for (unsigned i = 0; i < len; ++i) if (p[i] != want[i]) return false;
    return true;
}

bool ReadDword(unsigned va, unsigned* out) {
    if (!va || !out) return false;
    if (!PageReadable(va, 4u)) return false;
    *out = *(const unsigned*)(ULONG_PTR)va;
    return true;
}

bool ReadByte(unsigned va, unsigned char* out) {
    if (!va || !out) return false;
    if (!PageReadable(va, 1u)) return false;
    *out = *(const unsigned char*)(ULONG_PTR)va;
    return true;
}

void HexLine(unsigned va, unsigned len, char* out, unsigned cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    char* w = out;
    unsigned left = cap;
    for (unsigned i = 0; i < len && left > 4u; ++i) {
        unsigned char b = 0;
        if (!ReadByte(va + i, &b)) b = 0;
        wsprintfA(w, "%02X ", (unsigned)b);
        w += 3; left -= 3u;
    }
}

// Resolve native addresses relative to the actual loaded module base.
unsigned ModuleBase() {
    HMODULE m = GetModuleHandleA(0);
    return (unsigned)(ULONG_PTR)m;
}

bool ProcessIsAnalysedImage() {
    return ModuleBase() == kImageBase;
}

// ===========================================================================
// 5. the identity of the running image (G1) - PE fields AND the file's SHA-256
// ===========================================================================
bool Sha256FileHex(const char* path, char* out, unsigned cap) {
    if (!path || !out || cap < kSha256HexLen + 1u) return false;
    out[0] = '\0';
    HCRYPTPROV prov = 0;
    HCRYPTHASH hash = 0;
    bool ok = false;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (file != INVALID_HANDLE_VALUE) {
        if (CryptAcquireContextA(&prov, 0, 0, PROV_RSA_AES, CRYPT_VERIFYCONTEXT)) {
            if (CryptCreateHash(prov, CALG_SHA_256, 0, 0, &hash)) {
                unsigned char buf[65536];
                DWORD got = 0;
                for (;;) {
                    if (!ReadFile(file, buf, sizeof(buf), &got, 0) || got == 0) break;
                    if (!CryptHashData(hash, buf, got, 0)) break;
                }
                unsigned char digest[32];
                DWORD dlen = sizeof(digest);
                if (CryptGetHashParam(hash, HP_HASHVAL, digest, &dlen, 0) && dlen == 32u) {
                    static const char* hex = "0123456789ABCDEF";
                    for (unsigned i = 0; i < 32u; ++i) {
                        out[i * 2u] = hex[(digest[i] >> 4) & 0xFu];
                        out[i * 2u + 1u] = hex[digest[i] & 0xFu];
                    }
                    out[64] = '\0';
                    ok = true;
                }
            }
        }
        CloseHandle(file);
    }
    if (hash) CryptDestroyHash(hash);
    if (prov) CryptReleaseContext(prov, 0);
    return ok;
}

// G1. PE32/i386, the pinned base/stamp/size - and, for the GAME path, the file hash. The self-test
// runs in a process whose main module is not DOW2.exe, so it asks for the PE half only (the hash
// of a foreign executable proves nothing); the game path asks for both.
bool PeIdentityOk(bool requireHash, char* why, unsigned whyCap) {
    const unsigned base = ModuleBase();
    if (base != kImageBase) { lstrcpynA(why, "base_not_00400000", whyCap); return false; }
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)(ULONG_PTR)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) { lstrcpynA(why, "no_mz", whyCap); return false; }
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(ULONG_PTR)(base + (unsigned)dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) { lstrcpynA(why, "no_pe", whyCap); return false; }
    if (nt->FileHeader.Machine != kMachineI386) { lstrcpynA(why, "not_i386", whyCap); return false; }
    if (nt->FileHeader.TimeDateStamp != kTimeDateStamp) { lstrcpynA(why, "timestamp", whyCap); return false; }
    if (nt->OptionalHeader.SizeOfImage != kSizeOfImage) { lstrcpynA(why, "sizeofimage", whyCap); return false; }
    if (nt->OptionalHeader.ImageBase != kImageBase) { lstrcpynA(why, "optionalbase", whyCap); return false; }
    if (!requireHash) return true;
#if defined(LSS_UNIFIED_RUNTIME)
    lss::runtime::VerifiedGameImage proof = {};
    if (!lss::runtime::GetVerifiedGameImage(&proof) || proof.image_base != base) {
        lstrcpynA(why, "verified_game_image_unavailable", whyCap);
        return false;
    }
    if (lstrcmpiA(proof.sha256, kExeSha256) != 0) {
        lstrcpynA(why, "sha256_mismatch", whyCap);
        return false;
    }
    return true;
#else
    char path[MAX_PATH];
    path[0] = '\0';
    if (!GetModuleFileNameA(0, path, sizeof(path))) { lstrcpynA(why, "no_module_path", whyCap); return false; }
    char got[80];
    if (!Sha256FileHex(path, got, sizeof(got))) { lstrcpynA(why, "hash_failed", whyCap); return false; }
    if (lstrcmpiA(got, kExeSha256) != 0) { lstrcpynA(why, "sha256_mismatch", whyCap); return false; }
    return true;
#endif
}

// ===========================================================================
// 6. the opt-in carrier (read ONCE at install; never on the hook path)
// ===========================================================================
unsigned    g_enable    = kEnableDefault;
bool        g_enableSet = false;
const char* g_enableSrc = "unset";
unsigned    g_productSessionRequired = 0u;
const char* g_productSessionRequiredSrc = "config_absent";
unsigned    g_trackedMask = kTrackedMaskDefault;
bool        g_slotsSet = false;
const char* g_slotsSrc = "unset";
char        g_slotsRaw[64] = { 0 };
char        g_slotsWhy[64] = { 0 };
bool        g_configLogged = false;

char g_configPath[MAX_PATH];
bool g_configPathOk = false;
#if !defined(LSS_FINAL_STAND_RUNTIME)
char g_testPath[MAX_PATH] = { 0 };

// Resolve the legacy configuration path from the module's workspace root marker.
bool ResolveConfigPath() {
    if (g_configPathOk) return true;
    char dll[MAX_PATH];
    dll[0] = '\0';
    HMODULE self = 0;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCSTR)&ResolveConfigPath, &self);
    if (!GetModuleFileNameA(self, dll, sizeof(dll))) return false;
    const char* marker = "\\dow2-last-stand\\";
    const unsigned mlen = (unsigned)lstrlenA(marker);
    char* hit = 0;
    for (char* p = dll; *p; ++p) {
        bool match = true;
        for (unsigned i = 0; i < mlen; ++i) { if (p[i] != marker[i]) { match = false; break; } }
        if (match) { hit = p + mlen; break; }
    }
    if (!hit) return false;
    const unsigned rootLen = (unsigned)(hit - dll);
    if (rootLen + (unsigned)lstrlenA(kConfigRelPath) + 1u >= sizeof(g_configPath)) return false;
    for (unsigned i = 0; i < rootLen; ++i) g_configPath[i] = dll[i];
    g_configPath[rootLen] = '\0';
    lstrcatA(g_configPath, kConfigRelPath);
    g_configPathOk = true;
    return true;
}

// The test leaf is a SIBLING of the production file in the same directory, so "which file was
// read" stays answerable (the lesson player validation's revision-4 PATH bug taught).
bool BuildTestPath() {
    if (g_testPath[0]) return true;
    if (!g_configPathOk && !ResolveConfigPath()) return false;
    const char* last = 0;
    for (const char* p = g_configPath; *p; ++p) if (*p == '\\' || *p == '/') last = p;
    if (!last) return false;
    const unsigned dirLen = (unsigned)(last - g_configPath) + 1u;
    if (dirLen + (unsigned)lstrlenA(kTestConfigLeaf) + 1u >= sizeof(g_testPath)) return false;
    for (unsigned i = 0; i < dirLen; ++i) g_testPath[i] = g_configPath[i];
    g_testPath[dirLen] = '\0';
    lstrcatA(g_testPath, kTestConfigLeaf);
    return true;
}

void ConfigTrimInPlace(char* s) {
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

// The only two accepted values are the single characters `0` and `1`. "off", "true", "2", "01",
// "-0" and an empty value all leave the module at its compiled default.
bool ParseSwitch(const char* v, unsigned* out) {
    if (!v || !*v || v[1] != '\0') return false;
    if (v[0] == '0') { *out = 0u; return true; }
    if (v[0] == '1') { *out = 1u; return true; }
    return false;
}

// --- `slots`: a comma/space separated list of slot INDICES --------------------
// THE SLOT SET IS THE WHOLE SAFETY PROPERTY OF THIS MODULE, so the parser is strict and every
// refusal names its own sub-branch. Returns 0 on success; on failure `why` carries one of: empty,
// too_long, entry_not_a_number, entry_leading_zero, entry_out_of_range, too_many_entries,
// no_entries.
int ParseSlotList(const char* v, unsigned* maskOut, char* why, unsigned whyCap) {
    *maskOut = 0u;
    why[0] = '\0';
    if (!v || !v[0]) { lstrcpynA(why, "empty", whyCap); return 1; }
    // AN EMPTY OR ALL-SEPARATOR VALUE IS ONE REFUSAL, not two: `slots=` and `slots= ` and `slots=,,`
    // all mean "no slot named", and the reason must say exactly that rather than splitting into
    // `empty` and `no_entries` by spelling.
    {
        bool anyEntry = false;
        for (const char* p = v; *p; ++p) {
            if (*p != ',' && *p != ';' && *p != ' ' && *p != '\t') { anyEntry = true; break; }
        }
        if (!anyEntry) { lstrcpynA(why, "empty", whyCap); return 1; }
    }
    const unsigned len = (unsigned)lstrlenA(v);
    if (len > kSlotsListMax) { lstrcpynA(why, "too_long", whyCap); return 1; }
    unsigned mask = 0u;
    unsigned entries = 0u;
    unsigned i = 0u;
    for (;;) {
        while (i < len && (v[i] == ',' || v[i] == ' ' || v[i] == '\t' || v[i] == ';')) ++i;
        if (i >= len) break;
        const unsigned start = i;
        while (i < len && v[i] != ',' && v[i] != ' ' && v[i] != '\t' && v[i] != ';') ++i;
        const unsigned n = i - start;
        if (n == 0u) continue;
        if (n > 2u) { lstrcpynA(why, "entry_not_a_number", whyCap); return 1; }
        if (n == 2u && v[start] == '0') { lstrcpynA(why, "entry_leading_zero", whyCap); return 1; }
        unsigned value = 0u;
        for (unsigned k = 0; k < n; ++k) {
            const char c = v[start + k];
            if (c < '0' || c > '9') { lstrcpynA(why, "entry_not_a_number", whyCap); return 1; }
            value = value * 10u + (unsigned)(c - '0');
        }
        if (value > kSlotIndexMax) { lstrcpynA(why, "entry_out_of_range", whyCap); return 1; }
        if (++entries > kSlotsMax) { lstrcpynA(why, "too_many_entries", whyCap); return 1; }
        mask |= (1u << value);
    }
    if (mask == 0u) { lstrcpynA(why, "no_entries", whyCap); return 1; }
    *maskOut = mask;
    return 0;
}

// Reads the carrier. ALWAYS resets to the compiled defaults first, so a stale value can never
// survive a failed read. An unknown key is ignored; a malformed `enable` aborts the whole file (so
// `slots` then keeps its own compiled default); a malformed `slots` never disarms `enable`.
void LoadConfigAt(const char* path) {
    g_enable = kEnableDefault;
    g_enableSet = false;
    g_enableSrc = "unset";
    g_productSessionRequired = 0u;
    g_productSessionRequiredSrc = "config_absent";
    LssReadProductSessionRequiredV1(path, &g_productSessionRequired,
                                   &g_productSessionRequiredSrc);
    g_trackedMask = kTrackedMaskDefault;
    g_slotsSet = false;
    g_slotsSrc = "unset";
    g_slotsRaw[0] = '\0';
    g_slotsWhy[0] = '\0';

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) {
        g_enableSrc = "config_absent";
        g_slotsSrc = "config_absent";
        return;
    }
    char buf[kConfigReadMax + 1u];
    DWORD got = 0;
    const BOOL readOk = ReadFile(h, buf, kConfigReadMax, &got, 0);
    CloseHandle(h);
    if (!readOk) {
        g_enableSrc = "config_unreadable";
        g_slotsSrc = "config_unreadable";
        return;
    }
    buf[got] = '\0';

    bool inSection = false, sawSection = false;
    bool sawKey = false, parsed = false, sawSlots = false, parsedSlots = false;
    unsigned value = 0u;
    unsigned slotsMask = kTrackedMaskDefault;
    char line[256];
    unsigned ln = 0;
    for (unsigned i = 0; i <= got; ++i) {
        const char c = (i < got) ? buf[i] : '\n';
        if (c != '\n' && ln + 1u < sizeof(line)) { line[ln++] = c; continue; }
        line[ln] = '\0';
        ln = 0;
        ConfigTrimInPlace(line);
        if (line[0] == ';' || line[0] == '#' || line[0] == '\0') continue;
        if (line[0] == '[') {
            char sec[64];
            unsigned k = 0;
            for (unsigned j = 1u; line[j] && line[j] != ']' && k + 1u < sizeof(sec); ++j) sec[k++] = line[j];
            sec[k] = '\0';
            ConfigTrimInPlace(sec);
            inSection = (lstrcmpiA(sec, kConfigSection) == 0);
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
        ConfigTrimInPlace(key);
        if (lstrcmpiA(key, kConfigKeySlots) == 0) {
            // The slot set. A malformed value leaves THIS key at its compiled default and says so
            // - it never aborts the file and never touches `enable`.
            sawSlots = true;
            char sval[96];
            lstrcpynA(sval, line + eq + 1u, sizeof(sval));
            ConfigTrimInPlace(sval);
            lstrcpynA(g_slotsRaw, sval, sizeof(g_slotsRaw));
            char why[64];
            if (ParseSlotList(sval, &slotsMask, why, sizeof(why)) != 0) {
                lstrcpynA(g_slotsWhy, why, sizeof(g_slotsWhy));
                g_slotsSrc = "config_malformed";
                continue;
            }
            parsedSlots = true;
            continue;
        }
        if (lstrcmpiA(key, kConfigKey) != 0) continue;
        // Only the first enable key in the section is used.
        if (sawKey) continue;
        sawKey = true;
        char val[64];
        lstrcpynA(val, line + eq + 1u, sizeof(val));
        ConfigTrimInPlace(val);
        if (!ParseSwitch(val, &value)) {
            // THE ABORT ARM. The module's own fail direction: a malformed `enable` refuses the WHOLE
            // file, so `slots` is never read. The other key's state must still be NAMEABLE rather than
            // left at its reader-initial `unset`, or a read-back would have to guess whether the
            // carrier said nothing about `slots` or the walk died before reaching it.
            g_enableSrc = "config_malformed";
            g_slotsSrc = "config_absent";
            g_slotsWhy[0] = '\0';
            return;
        }
        parsed = true;
    }

    if (!sawSection) {
        g_enableSrc = "config_section_missing";
        g_slotsSrc = "config_section_missing";
        return;
    }
    if (!sawKey)       { g_enableSrc = "config_key_missing"; }
    else if (!parsed)  { g_enableSrc = "config_malformed"; return; }
    else {
        g_enable = value;
        g_enableSet = true;
        g_enableSrc = (value == 0u) ? "config_file_off" : "config_file_on";
    }
    if (!sawSlots)          g_slotsSrc = "config_key_missing";
    else if (!parsedSlots)  g_slotsSrc = "config_malformed";   // g_slotsWhy names the sub-branch
    else {
        g_trackedMask = slotsMask;
        g_slotsSet = true;
        g_slotsSrc = "config_file_set";
    }
}
#endif

void LoadConfig() {
#if defined(LSS_UNIFIED_RUNTIME)
    g_enable = 1u;
    g_enableSet = true;
    g_enableSrc = "product_default";
    g_productSessionRequired = 1u;
    g_productSessionRequiredSrc = "runtime_product";
    g_trackedMask = kTrackedMaskDefault;
    g_slotsSet = true;
    g_slotsSrc = "product_default";
    lstrcpynA(g_slotsRaw, kSlotsDefaultText, sizeof(g_slotsRaw));
    g_slotsWhy[0] = '\0';
    return;
#else
    if (!ResolveConfigPath()) {
        g_enableSrc = "config_path_unresolved";
        g_slotsSrc = "config_path_unresolved";
        return;
    }
    LoadConfigAt(g_configPath);
#endif
}

void SlotsListText(unsigned mask, char* out, unsigned cap) {
    out[0] = '\0';
    for (unsigned s = 0; s <= kSlotIndexMax; ++s) {
        if (!(mask & (1u << s))) continue;
        char one[8];
        wsprintfA(one, "%s%u", (out[0] ? "," : ""), s);
        lstrcatA(out, one);
        if ((unsigned)lstrlenA(out) + 8u >= cap) break;
    }
    if (out[0] == '\0') lstrcpynA(out, "(none)", cap);
}

void LogConfig() {
#if defined(LSS_UNIFIED_RUNTIME)
    if (!RuntimeLogsEnabled()) return;
#endif
    if (g_configLogged) return;
    g_configLogged = true;
    char list[64];
    SlotsListText(g_trackedMask, list, sizeof(list));
    Log("LOADING_ROWS_CONFIG enable=%u src=%s product_session_required=%u product_src=%s "
        "slots=%s slots_src=%s slots_why=%s mask=0x%08X path=%s",
        g_enable, g_enableSrc, g_productSessionRequired, g_productSessionRequiredSrc, list, g_slotsSrc,
        (g_slotsWhy[0] ? g_slotsWhy : "-"), g_trackedMask,
        (g_configPathOk ? g_configPath : "(unresolved)"));
}

// ===========================================================================
// 7. counters, and the log's own view of what happened
// ===========================================================================
unsigned g_refusals = 0;         // INSTALL refusals only (CountGuard) - a runtime skip is not one
unsigned g_hits = 0;             // every hit the stub asked about, tracked or not
unsigned g_substitutions = 0;    // tracked slots whose substitution was ALLOWED and performed
unsigned g_skips = 0;            // tracked slots whose substitution the RUNTIME guard WITHHELD
unsigned g_skipLogs = 0;         // ... and how many `SKIP` LINES were actually written (0 or 1)
unsigned g_observedMask = 0;
bool g_builderRefusalLogged = false; // the first index-bound frozen product refusal at site 1
// BOTH `why` STRINGS ARE COPIED, NOT POINTED AT. The callers pass a stack buffer (`char sub[64]` in
// `PlanAndVerify`, `char why[64]` in `LpHitGate`), so storing the POINTER would leave the guard's own
// name dangling the moment the caller returned - and the self-test host, the OBSERVED line and the
// log all read these back later. Measured here: the runtime skip's reason compared unequal to the
// string it had just been handed, because the buffer had been reused.
char g_skipWhy[64] = "";         // the FIRST withheld substitution's named sub-branch
bool g_skipLogged = false;       // ... logged ONCE, then only counted (bounded logging)
const char* g_lastGuard = "ok";  // always a string LITERAL (GuardName), so a pointer is safe here
char g_lastWhy[96] = "";         // the last refusal's sub-branch, COPIED for the same reason
bool g_lastRefused = false;
unsigned g_stubPage = 0;
unsigned g_formVa = 0;
unsigned g_giVa = 0;
unsigned g_slotVa = 0;           // the slot the LAST substituted hit was about (the hook's own ESI)
bool g_installed = false;
bool g_disabled = false;

// --- G8's counters -----------------------------------------
// A KIND REFUSAL IS NOT A GAMEINFO SKIP AND IS NOT A NAMED-SLOT EVENT, so it gets its own counters
// rather than being folded into `g_skips`/`g_nameWithheld`: the OBSERVED line must be able to say
// "this module was armed and deliberately did NOT act for a row another machine owns", which is a
// different sentence from "the substitution was withheld because the GameInfo was unusable".
unsigned g_kindRefusals = 0;         // site 1: tracked slots whose participant kind is not local
unsigned g_kindLogs = 0;             // ... and how many SKIP lines were written (0 or 1, bounded)
char     g_kindWhy[64] = "";         // the FIRST such refusal's named direction, COPIED
bool     g_kindLogged = false;
unsigned g_nameKindRefusals = 0;     // site 2: the same, for the by-value slot copy
unsigned g_nameKindLogs = 0;
char     g_nameKindWhy[64] = "";
bool     g_nameKindLogged = false;

// Render each distinct row-name event once and count subsequent hits.
unsigned g_nameHits = 0;         // every call to the NAME gate, tracked or not
unsigned g_nameOurs = 0;         // tracked slots whose name came from slot+0x04 (ARM A)
unsigned g_nameVanilla = 0;      // NOT-tracked type-1/4 slots left on the engine's own ARM B
unsigned g_nameVanillaLogged = 0;// ... of which exactly ONE line was written (bounded logging)
unsigned g_nameWithheld = 0;     // TRACKED, but the runtime guard withheld ARM A (counted)
unsigned g_nameSkipLogs = 0;     // ... and how many SKIP lines were actually written (0 or 1)
unsigned g_nameObservedMask = 0; // which slot indexes were actually named by this module
char     g_nameSkipWhy[64] = ""; // the FIRST withheld name's named sub-branch, COPIED
bool     g_nameSkipLogged = false;
unsigned g_nameLastSlot = 0xFFFFFFFFu;   // the last VANILLA slot named in the log line

void CountGuard(int g, const char* why) {
    if (g == kLpOk) return;
    ++g_refusals;
    g_lastGuard = GuardName(g);
    lstrcpynA(g_lastWhy, why ? why : "", sizeof(g_lastWhy));   // COPIED: the caller's buffer dies
    g_lastRefused = true;
    Log("LOADING_ROWS REFUSED guard=%s why=%s", g_lastGuard, g_lastWhy);
}

// THE RUNTIME SKIP REPORTER (G4's failure arm). It is NOT a `CountGuard`: the install was not
// refused, the hook IS armed, and `LpRefusals()` therefore must not move. What it does is NAME the
// reason on the FIRST withheld substitution and COUNT every one of them, so the log tells the truth
// ("the module is armed and deliberately substituted nothing") without a line per hit.
void ReportSkipAs(const char* guard, const char* why) {
    ++g_skips;
    if (!g_skipWhy[0]) lstrcpynA(g_skipWhy, (why && why[0]) ? why : "unknown", sizeof(g_skipWhy));
    if (g_skipLogged) return;
    g_skipLogged = true;
    ++g_skipLogs;   // the number of SKIP lines actually written: 0 or 1, by construction
    Log("LOADING_ROWS SKIP guard=%s why=%s slot=unreadable hits=%u skipped=%u "
        "(the configured product/row guard withheld the substitution: nothing is written and "
        "the engine's own path is taken)",
        guard ? guard : "unknown", g_skipWhy, g_hits, g_skips);
}

void ReportSkip(const char* why) {
    ReportSkipAs(GuardName(kGuardFormGameInfo), why);
}

void ReportProductSkip(const char* why) {
    ReportSkipAs("product_session_refused", why);
}

// SITE 1's product refusal is separate evidence from SITE 2's NAME callback. The engine slot index
// and the validated frozen product snapshot come from the same LpHitGate invocation; the refusal
// count has already advanced through ReportProductSkip(). Keep this one bounded record distinct
// from the generic SKIP line, whose legacy slot field intentionally remains unreadable.
#if !defined(LSS_FINAL_STAND_RUNTIME)
void ReportBuilderProductRefusal(unsigned slotIndex, const LssSessionStateV1* snapshot,
                                 const char* why) {
    if (g_builderRefusalLogged || !snapshot || slotIndex < 1u || slotIndex > 2u) return;
    g_builderRefusalLogged = true;
    Log("LOADING_ROWS BUILDER_REFUSAL source=LpHitGate site=0x004A18DB slot=%u phase=%u "
        "generation=%u freeze_generation=%u product_kind=%u why=%s hits=%u withheld=%u",
        slotIndex, snapshot->phase, snapshot->generation, snapshot->freeze_generation,
        snapshot->slots[slotIndex - 1u].kind, why ? why : "unknown", g_hits, g_skips);
}
#endif

// SITE 2's runtime reporter. Same rule as the one above: the FIRST withheld event is NAMED, once per
// run, and every later one is COUNTED.
void ReportNameSkipAs(const char* guard, const char* why) {
    ++g_nameWithheld;
    if (!g_nameSkipWhy[0]) lstrcpynA(g_nameSkipWhy, (why && why[0]) ? why : "unknown", sizeof(g_nameSkipWhy));
    if (g_nameSkipLogged) return;
    g_nameSkipLogged = true;
    ++g_nameSkipLogs;
    Log("LOADING_ROWS NAME SKIP guard=%s why=%s hits=%u withheld=%u "
        "(the slot copy the name formatter owns is not usable: ARM A is WITHHELD and the engine's "
        "own ARM B - the localised difficulty name - is replayed byte for byte)",
        guard ? guard : "unknown", g_nameSkipWhy, g_nameHits, g_nameWithheld);
}

void ReportNameSkip(const char* why) {
    ReportNameSkipAs(GuardName(kGuardNameSlotCopy), why);
}

void ReportNameProductSkip(const char* why) {
    ReportNameSkipAs("product_session_refused", why);
}

// G8's OWN REPORTERS. Same rule as the two above - the FIRST refusal is NAMED
// once per run and every later one is COUNTED - but a distinct pair of counters and a distinct
// guard name, because this refusal is about WHO the row belongs to and not about whether an object
// could be read. `participant_kind` says it in one word in the log and in `LpKindWhy()`.
//
// THE REFUSED KIND IS PART OF THE REASON (`participant_not_local_3`), not only of the `slot_kind=`
// field: the module records the FIRST refusal's reason once and counts the rest, so a fixed reason
// string could not be checked against a specific row (measured: `detail 2862` while this guard was
// written), and "which value was refused" is the fact a reviewer needs.
void ReportKindSkip(const char* why, int kind) {
    ++g_kindRefusals;
    if (!g_kindWhy[0]) {
        wsprintfA(g_kindWhy, "%s_%d", (why && why[0]) ? why : "unknown", kind);
    }
    if (g_kindLogged) return;
    g_kindLogged = true;
    ++g_kindLogs;
    Log("LOADING_ROWS SKIP guard=%s why=%s slot_kind=%d local_max=%u hits=%u refused=%u "
        "(the tracked slot's participant is NOT one this module was built for: the substitution is "
        "WITHHELD - nothing is written and the engine's own path is taken)",
        GuardName(kGuardParticipantKind), g_kindWhy, kind, kKindLocalParticipantMax, g_hits,
        g_kindRefusals);
}

void ReportNameKindSkip(const char* why, int kind) {
    ++g_nameKindRefusals;
    if (!g_nameKindWhy[0]) {
        wsprintfA(g_nameKindWhy, "%s_%d", (why && why[0]) ? why : "unknown", kind);
    }
    if (g_nameKindLogged) return;
    g_nameKindLogged = true;
    ++g_nameKindLogs;
    Log("LOADING_ROWS NAME SKIP guard=%s why=%s copy_kind=%d local_max=%u hits=%u refused=%u "
        "(the tracked copy's participant is NOT one this module was built for: ARM A is WITHHELD and "
        "the engine's own ARM B - the localised difficulty name - is replayed byte for byte)",
        GuardName(kGuardParticipantKind), g_nameKindWhy, kind, kKindLocalParticipantMax, g_nameHits,
        g_nameKindRefusals);
}

// Both sites share this allow-list: kinds 0 and 1 may be handled; every other
// kind refuses. A bit test would not represent the engine's participant kinds.
bool ParticipantIsLocalKind(unsigned kind) {
    return kind <= kKindLocalParticipantMax;
}

#if !defined(LSS_FINAL_STAND_RUNTIME)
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

bool CurrentProductSlotAllowsAi(unsigned slotIndex, const char** reason,
                                LssSessionStateV1* snapshotOut, bool* snapshotAccepted) {
    if (snapshotAccepted) *snapshotAccepted = false;
    if (!snapshotOut) {
        if (reason) *reason = "snapshot_output_missing";
        return false;
    }
    ZeroMemory(snapshotOut, sizeof(*snapshotOut));
    if (!LssCurrentProductSessionAllowsWritesV1(1u, snapshotOut, reason)) return false;
    if (snapshotAccepted) *snapshotAccepted = true;
    return ProductSnapshotAllowsAiSlot(1u, snapshotOut, slotIndex, reason);
}

bool CurrentProductSlotAllowsAi(unsigned slotIndex, const char** reason) {
    LssSessionStateV1 snapshot;
    bool snapshotAccepted = false;
    return CurrentProductSlotAllowsAi(slotIndex, reason, &snapshot, &snapshotAccepted);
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
    s.slots[1].kind = LSS_SLOT_OPEN;
    s.slots[1].level = 0u;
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
#endif

// ===========================================================================
// 8. the emitted stub - built here, executed by the engine
// ===========================================================================
// `stubVa` is the address the stub WILL live at: its TWO rel32 fields are computed from it - the
// call into `LpHitGate` and the jump back to 0x004A18E0 - each modulo 2^32, so an allocation on the
// far side of the 32-bit wrap still resolves. Both targets are RUNTIME addresses (the stub page can
// be anywhere and the module does not assume its own ImageBase), so both are read from the symbols
// themselves rather than from a constant.
//
// THE MASK IS NO LONGER WRITTEN INTO THE STUB, AND THAT IS DELIBERATE. The stub carries no policy at
// all: it asks `LpHitGate()` whether this slot may be substituted and obeys the answer, which puts
// the configured set in ONE place in C (`g_trackedMask`, the value `SlotMaskOk()` vets) instead of
// in two places that could drift. The `mask` parameter is kept because it is part of the
// `LpBuildStub` export the self-test host calls; it is no longer an input to the emitted bytes.
//
// THE GATE THE STUB CALLS. Declared here because the stub's rel32 is built from its address; DEFINED
// in section 9, where the derivation it performs is documented. `slotVa` is the engine's own ESI
// (`&slot[i]`), `formVa` is the frame's form register, and `giVa` is THE GAMEINFO THE FRAME CARRIES
// (`[ebp+0xc]`) - the argument, never a global-chain walk and never a form dereference.
extern "C" unsigned __cdecl LpHitGate(unsigned slotVa, unsigned formVa, unsigned giVa);

unsigned StubGateTarget(const unsigned char* stub, unsigned stubVa) {
    if (!stub) return 0u;
    unsigned rel = 0u;
    for (unsigned i = 0; i < 4u; ++i) rel |= ((unsigned)stub[kStubCallOff + i]) << (8u * i);
    return stubVa + kStubCallVa + 5u + rel;
}

unsigned BuildStub(unsigned char* out, unsigned stubVa, unsigned mask) {
    (void)mask;   // the gate applies the configured set; the stub carries no immediate (see above)
    if (!out) return 0u;
    for (unsigned i = 0; i < kStubLen; ++i) out[i] = 0x90;   // never leave a hole
    for (unsigned i = 0; i < kSiteSteal; ++i) out[i] = kSiteBytes[i];   // displaced, VERBATIM
    out[5]  = 0x9C;                                        // pushfd  (THE ENTRY FLAGS)
    out[6]  = 0x52;                                        // push edx  (the first scratch register)
    out[7]  = 0x51;                                        // push ecx  (the second one)
    out[8]  = 0x8B; out[9] = 0x55; out[10] = 0x0C;         // mov edx,[ebp+0xc] (THE GAMEINFO)
    out[11] = 0x52;                                        // push edx  (argument 2)
    out[12] = 0x53;                                        // push ebx  (argument 1: the FORM)
    out[13] = 0x56;                                        // push esi  (argument 0: &slot[i])
    out[14] = 0xE8;                                        // call rel32 -> LpHitGate
    {
        const unsigned rel = (unsigned)(ULONG_PTR)&LpHitGate - (stubVa + kStubCallVa + 5u);
        out[15] = (unsigned char)(rel & 0xFFu);
        out[16] = (unsigned char)((rel >> 8) & 0xFFu);
        out[17] = (unsigned char)((rel >> 16) & 0xFFu);
        out[18] = (unsigned char)((rel >> 24) & 0xFFu);
    }
    out[19] = 0x83; out[20] = 0xC4; out[21] = 0x0C;        // add esp,12 (cdecl: the CALLER drops)
    out[22] = 0x85; out[23] = 0xC0;                        // test eax,eax (the GATE's verdict)
    out[24] = 0x74; out[25] = 0x04;                        // je +4 -> NOT usable: EAX = the type
    out[26] = 0x33; out[27] = 0xC0;                        // xor eax,eax (THE SUBSTITUTION)
    out[28] = 0xEB; out[29] = 0x02;                        // jmp +2 -> the epilogue
    out[30] = 0x8B; out[31] = 0x06;                        // mov eax,[esi] (the engine's own type)
    out[32] = 0x59;                                        // pop ecx
    out[33] = 0x5A;                                        // pop edx
    out[34] = 0x9D;                                        // popfd (the entry flags, restored)
    out[35] = 0xE9;                                        // jmp rel32 -> 0x004A18E0
    const unsigned rel = kResumeVa - (stubVa + kStubJumpVa + 5u);
    out[36] = (unsigned char)(rel & 0xFFu);
    out[37] = (unsigned char)((rel >> 8) & 0xFFu);
    out[38] = (unsigned char)((rel >> 16) & 0xFFu);
    out[39] = (unsigned char)((rel >> 24) & 0xFFu);
    return kStubLen;
}

unsigned StubJumpTarget(const unsigned char* stub, unsigned stubVa) {
    if (!stub) return 0u;
    unsigned rel = 0u;
    for (unsigned i = 0; i < 4u; ++i) rel |= ((unsigned)stub[kStubJumpOff + i]) << (8u * i);
    return stubVa + kStubJumpVa + 5u + rel;
}

// The stub's own fields, re-derived from the bytes that are about to be written (or were): "the stub
// is the stub" is a CHECK and not a hope. The two rel32 fields are not decoration - the call must
// land on THIS module's gate and the jump on the engine's own continuation, so a stub built for
// another address (or against a stale symbol) fails here rather than in a match.
bool StubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned mask) {
    (void)mask;   // the configured set is not a stub field any more (see the note above)
    if (!stub) return false;
    for (unsigned i = 0; i < kSiteSteal; ++i) if (stub[i] != kSiteBytes[i]) return false;
    if (stub[5] != 0x9C || stub[6] != 0x52 || stub[7] != 0x51) return false;
    if (stub[8] != 0x8B || stub[9] != 0x55 || stub[10] != 0x0C) return false;
    if (stub[11] != 0x52 || stub[12] != 0x53 || stub[13] != 0x56) return false;
    if (stub[14] != 0xE8) return false;
    if (stub[19] != 0x83 || stub[20] != 0xC4 || stub[21] != 0x0C) return false;
    if (stub[22] != 0x85 || stub[23] != 0xC0) return false;
    if (stub[24] != 0x74 || stub[25] != 0x04) return false;
    if (stub[26] != 0x33 || stub[27] != 0xC0) return false;
    if (stub[28] != 0xEB || stub[29] != 0x02) return false;
    if (stub[30] != 0x8B || stub[31] != 0x06) return false;
    if (stub[32] != 0x59 || stub[33] != 0x5A || stub[34] != 0x9D) return false;
    if (stub[35] != 0xE9) return false;
    if (StubGateTarget(stub, stubVa) != (unsigned)(ULONG_PTR)&LpHitGate) return false;
    return StubJumpTarget(stub, stubVa) == kResumeVa;
}

// ===========================================================================
// 8b. Row-name and identity stubs
// ===========================================================================
// Same discipline as section 8, one stub per site: the rel32 fields are computed from the address
// the stub WILL live at, every other byte is a literal the self-test decodes against the documented
// skeleton, and NOTHING here carries the slot policy - the configured set lives in one place
// (`g_trackedMask`, applied by each site's gate) instead of in three that could drift.
//
// THE GATE the stub calls. Declared here because its rel32 is built from its address; defined in
// section 9b, where the derivation it performs is documented.
extern "C" unsigned __cdecl LpNameGate(unsigned frameVa);

// One generic reader for extra stubs' rel32 fields: `opcodeOff` is the byte of the `E8`/`E9`
// and the target is `opcodeOff + 5 + rel32`. (Site 1's own two accessors stay as they are: they are
// pinned by the existing checks and there is no reason to move working code.)
unsigned Rel32Target(const unsigned char* p, unsigned opcodeOff, unsigned va) {
    if (!p) return 0u;
    unsigned rel = 0u;
    for (unsigned i = 0; i < 4u; ++i) rel |= ((unsigned)p[opcodeOff + 1u + i]) << (8u * i);
    return va + opcodeOff + 5u + rel;
}

void PutRel32(unsigned char* out, unsigned opcodeOff, unsigned va, unsigned target) {
    const unsigned rel = target - (va + opcodeOff + 5u);
    out[opcodeOff + 1u] = (unsigned char)(rel & 0xFFu);
    out[opcodeOff + 2u] = (unsigned char)((rel >> 8) & 0xFFu);
    out[opcodeOff + 3u] = (unsigned char)((rel >> 16) & 0xFFu);
    out[opcodeOff + 4u] = (unsigned char)((rel >> 24) & 0xFFu);
}

extern "C" unsigned __cdecl LpHostCardIdentity(unsigned slotVa, unsigned originalHeroId);

unsigned HostCardGateVaFn() { return (unsigned)(ULONG_PTR)&LpHostCardIdentity; }

// SITE 4: the loading card's title and portrait are both selected from ESI after the engine loads
// `slot+0x1C`. Keep the displaced MOVs, ask our bounded host-selection reader for the current native
// selector ordinal, and resume before the engine's original bounds check.
unsigned BuildHostCardStub(unsigned char* out, unsigned stubVa, unsigned mask) {
    (void)mask;
    if (!out) return 0u;
    for (unsigned i = 0u; i < kHostCardStubLen; ++i) out[i] = 0x90;
    for (unsigned i = 0u; i < kHostCardSiteSteal; ++i) out[i] = kHostCardSiteBytes[i];
    out[6] = 0x9C;                         // preserve the renderer's incoming flags
    out[7] = 0x51;                         // save ECX, live at the resume point
    out[8] = 0x52;                         // save EDX
    out[9] = 0x50;                         // save the slot pointer in EAX
    out[10] = 0x56;                        // arg 2 = original slot+0x1C identity
    out[11] = 0x50;                        // arg 1 = the engine's slot pointer
    out[kHostCardStubCallVa] = 0xE8;
    PutRel32(out, kHostCardStubCallVa, stubVa, (unsigned)(ULONG_PTR)&LpHostCardIdentity);
    out[17] = 0x83; out[18] = 0xC4; out[19] = 0x08; // caller drops the two cdecl arguments
    out[20] = 0x8B; out[21] = 0xF0;                  // ESI = returned identity (display only)
    out[22] = 0x58;                                  // restore the slot pointer in EAX
    out[23] = 0x5A;                                  // restore EDX
    out[24] = 0x59;                                  // restore ECX
    out[25] = 0x9D;                                  // restore the original flags
    out[kHostCardStubJumpVa] = 0xE9;
    PutRel32(out, kHostCardStubJumpVa, stubVa, kHostCardResumeVa);
    return kHostCardStubLen;
}

bool HostCardStubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned mask) {
    (void)mask;
    if (!stub) return false;
    for (unsigned i = 0u; i < kHostCardSiteSteal; ++i)
        if (stub[i] != kHostCardSiteBytes[i]) return false;
    if (stub[6] != 0x9C || stub[7] != 0x51 || stub[8] != 0x52 || stub[9] != 0x50 ||
        stub[10] != 0x56 || stub[11] != 0x50 || stub[kHostCardStubCallVa] != 0xE8) return false;
    if (stub[17] != 0x83 || stub[18] != 0xC4 || stub[19] != 0x08 ||
        stub[20] != 0x8B || stub[21] != 0xF0 || stub[22] != 0x58 ||
        stub[23] != 0x5A || stub[24] != 0x59 || stub[25] != 0x9D ||
        stub[kHostCardStubJumpVa] != 0xE9) return false;
    if (Rel32Target(stub, kHostCardStubCallVa, stubVa) !=
        (unsigned)(ULONG_PTR)&LpHostCardIdentity) return false;
    return Rel32Target(stub, kHostCardStubJumpVa, stubVa) == kHostCardResumeVa;
}

// --- SITE 2: the row's NAME ---------------------------------------------------
//   off  bytes                    meaning
//    0   52                       push edx          ; the first scratch register (the gate may clobber)
//    1   51                       push ecx          ; the second one
//    2   55                       push ebp          ; ARG 0 = THE HOOK'S OWN FRAME (the 0xA8-byte copy)
//    3   e8 <rel32>               call LpNameGate   ; EAX = 1 -> OURS ; 0 -> the engine's own ARM B
//    8   83 c4 04                 add esp,4         ; __cdecl: the CALLER drops the one argument
//   11   59                       pop ecx
//   12   5a                       pop edx
//   13   85 c0                    test eax,eax      ; THE GATE'S VERDICT
//   15   74 13                    je +0x13 (-> 36)  ; NOT ours -> the engine's own ARM B
//   17   ff 75 0c                 push [ebp+0xc]    ; ARM A VERBATIM: the copy's +0x04 (the wide name)
//   20   57                       push edi          ; ARM A VERBATIM: the capacity (the engine's EDI)
//   21   56                       push esi          ; ARM A VERBATIM: the destination (the engine's ESI)
//   22   ff 15 <4>                call [kNameCopyFnIatVa]   ; ARM A VERBATIM: wcscpy_s
//   28   83 c4 0c                 add esp,12        ; ARM A VERBATIM: __cdecl
//   31   e9 <rel32>               jmp kNameResumeVa
//   36   ff 75 34                 push [ebp+0x34]   ; ARM B VERBATIM: the copy's +0x2C
//   39   e8 <rel32>               call kLocalizerVa ; ARM B VERBATIM: the difficulty name (`ret 4`)
//   44   e9 <rel32>               jmp kNameResumeVa
//   49   (kNameStubLen)
// NO `pushfd`, AND THAT IS A MEASUREMENT (section 2b): `0x004A0815` is a bare `jmp`, so the entry
// flags are dead, and each arm's own `call` leaves exactly the flags the engine's arm leaves.
unsigned BuildNameStub(unsigned char* out, unsigned stubVa, unsigned mask) {
    (void)mask;   // the gate applies the configured set (see the note above)
    if (!out) return 0u;
    for (unsigned i = 0; i < kNameStubLen; ++i) out[i] = 0x90;   // never leave a hole
    out[0]  = 0x52;                                              // push edx
    out[1]  = 0x51;                                              // push ecx
    out[2]  = 0x55;                                              // push ebp (ARG 0 = the frame)
    out[3]  = 0xE8;                                              // call rel32 -> LpNameGate
    PutRel32(out, kNameStubCallVa, stubVa, (unsigned)(ULONG_PTR)&LpNameGate);
    out[8]  = 0x83; out[9]  = 0xC4; out[10] = 0x04;              // add esp,4
    out[11] = 0x59;                                              // pop ecx
    out[12] = 0x5A;                                              // pop edx
    out[13] = 0x85; out[14] = 0xC0;                              // test eax,eax
    out[15] = 0x74; out[16] = 0x13;                              // je +0x13 -> the replayed ARM B
    out[17] = 0xFF; out[18] = 0x75; out[19] = 0x0C;              // push [ebp+0xc]  (ARM A)
    out[20] = 0x57;                                              // push edi        (ARM A)
    out[21] = 0x56;                                              // push esi        (ARM A)
    out[22] = 0xFF; out[23] = 0x15;                              // call [abs32]    (ARM A)
    out[24] = (unsigned char)(kNameCopyFnIatVa & 0xFFu);
    out[25] = (unsigned char)((kNameCopyFnIatVa >> 8) & 0xFFu);
    out[26] = (unsigned char)((kNameCopyFnIatVa >> 16) & 0xFFu);
    out[27] = (unsigned char)((kNameCopyFnIatVa >> 24) & 0xFFu);
    out[28] = 0x83; out[29] = 0xC4; out[30] = 0x0C;              // add esp,12      (ARM A)
    out[kNameStubArmAJumpVa] = 0xE9;                             // jmp rel32 -> the resume
    PutRel32(out, kNameStubArmAJumpVa, stubVa, kNameResumeVa);
    out[36] = 0xFF; out[37] = 0x75; out[38] = 0x34;              // push [ebp+0x34] (ARM B)
    out[kNameStubLocalizerCallVa] = 0xE8;                        // call rel32 -> the localiser
    PutRel32(out, kNameStubLocalizerCallVa, stubVa, kLocalizerVa);
    out[kNameStubArmBJumpVa] = 0xE9;                             // jmp rel32 -> the resume
    PutRel32(out, kNameStubArmBJumpVa, stubVa, kNameResumeVa);
    return kNameStubLen;
}

// The stub's own fields, re-derived from the bytes that are about to be written (or were). Every
// literal of the documented 49-byte skeleton is checked, and so are BOTH rel32 jumps (the resume is
// reached from both arms, so a stub whose second jump drifted would still look right).
bool NameStubFieldsConsistent(const unsigned char* stub, unsigned stubVa, unsigned mask) {
    (void)mask;
    if (!stub) return false;
    if (stub[0] != 0x52 || stub[1] != 0x51 || stub[2] != 0x55 || stub[3] != 0xE8) return false;
    if (stub[8] != 0x83 || stub[9] != 0xC4 || stub[10] != 0x04) return false;
    if (stub[11] != 0x59 || stub[12] != 0x5A) return false;
    if (stub[13] != 0x85 || stub[14] != 0xC0) return false;
    if (stub[15] != 0x74 || stub[16] != 0x13) return false;
    for (unsigned i = 0; i < 6u; ++i) if (stub[17u + i] != kNameArmABytes[i]) return false;
    // the ARM A call's own abs32 operand is the pinned IAT slot, byte for byte
    {
        const unsigned char* pin = kNameArmABytes + 7u;
        for (unsigned i = 0; i < 4u; ++i) if (stub[24u + i] != pin[i]) return false;
    }
    for (unsigned i = 0; i < 3u; ++i) if (stub[28u + i] != kNameArmABytes[11u + i]) return false;
    if (stub[31] != 0xE9) return false;
    if (stub[36] != 0xFF || stub[37] != 0x75 || stub[38] != 0x34) return false;
    if (stub[39] != 0xE8 || stub[44] != 0xE9) return false;
    if (Rel32Target(stub, 39u, stubVa) != kLocalizerVa) return false;
    if (Rel32Target(stub, kNameStubArmAJumpVa, stubVa) != kNameResumeVa) return false;
    if (Rel32Target(stub, kNameStubArmBJumpVa, stubVa) != kNameResumeVa) return false;
    if (Rel32Target(stub, kNameStubCallVa, stubVa) != (unsigned)(ULONG_PTR)&LpNameGate) return false;
    return true;
}


// ===========================================================================
// 9. the hook's handler - the ONLY code of this module the engine's thread runs
// ===========================================================================
// The engine's own row mapper `0x004A0844`, MODELLED from its bytes (this module does not call it -
// the engine does - it only derives the row the engine is about to fill):
//
//   004a0844  80 b8 98 0d 00 00 00   cmp byte ptr [eax+0xD98], 0    ; eax = GameInfo
//   004a084b  8b 89 98 00 00 00      mov ecx, [ecx+0x98]           ; ecx = slot index
//   004a0851  74 2a                  je 0x4a087d                   ; -> row = index
//   004a0853  f6 00 60               test byte ptr [eax], 0x60
//   004a0856  75 25                  jne 0x4a087d                  ; -> row = index
//   004a0870  6a 07 / 58            push 7 / pop eax              ; the MIRRORED arm:
//   004a0873  2b c1 / 99 / 2b c2 / d1 f8   eax = (7 - index) / 2
//   004a087a  03 c1                  add eax, ecx                  ; eax += index
//
// so the two arms are `row = index` and `row = (7 - index)/2 + index`.
unsigned RowIndexForSlot(unsigned giVa, unsigned slotIndex) {
    unsigned flags = 0;
    unsigned mirrored = 0;
    if (slotIndex > kSlotIndexMax) return slotIndex;
    if (!ReadDword(giVa, &flags)) return slotIndex;
    if (!ReadDword(giVa + kGiMirrorField, &mirrored)) return slotIndex;
    if (!mirrored) return slotIndex;
    if ((flags & 0x60u) != 0u) return slotIndex;
    return ((7u - slotIndex) / 2u) + slotIndex;
}

// The slot's own type, read for the per-slot log line WHEN THAT LINE IS RENDERED - i.e. at the first
// hit that substitutes the slot (see `RenderSubstituteLine`), not at install: at install the session
// does not exist yet.
//
// THE SLOTS ARE NOT AT THE GAMEINFO'S OWN ADDRESS: `[gi+0x810]` holds the ARRAY POINTER and
// `[gi+0x814]` the count (the engine's own 0x00419FBF `imul eax,eax,0xA8` + `add eax,[edi+0x810]`, and
// 0x004A18C1 `cmp [esi+0x814],0`). A read that SKIPPED the indirection would report the type of
// whatever sits at `gi + index*0xA8` - measured during development: it reported `type=0` for a
// companion slot the engine has as type 1, which is silently the wrong row in the log. The array
// pointer is therefore resolved here, and a page that is not committed is a MISSING measurement
// (`-1`), never a zero.
int TypeForSlot(unsigned giVa, unsigned slotIndex) {
    unsigned type = 0;
    unsigned array = 0;
    if (slotIndex > kSlotIndexMax) return -1;
    if (!ReadDword(giVa + kGiSlotArray, &array) || !array) return -1;
    if (!ReadDword(array + slotIndex * kSlotStride + kSlotType, &type)) return -1;
    return (int)type;
}

// The log's per-slot lines. Each is RENDERED ONCE, at the first hit that substitutes that slot, from
// the LIVE GameInfo the gate has just validated - so the hook path (which runs once per slot) appends
// an already-rendered string, allocates nothing, and has no failure mode of its own after that first
// hit. The renderer runs with `g_logLock` held by `LpHitGate`, because the engine's builder and its
// draw pass can be different threads and this buffer is shared state.
const unsigned kSubLinesMax = kSlotIndexMax + 1u;
const unsigned kSubLineCap  = 256u;
char  g_subLines[kSubLinesMax][kSubLineCap];
bool  g_subLinesReady[kSubLinesMax];
unsigned g_subLinesGeneration = 0u;
bool  g_subLineBuilt = false;   // ARMED at install; the individual lines are rendered lazily

// The form's own `+0x174` field, MEASURED against the GameInfo the frame carries: `1` = it holds the
// same pointer, `0` = it holds something else, `-` = it could not be read. It is evidence for the log,
// never a condition: the frame's own argument is the authority.
void FormGiText(unsigned formVa, unsigned giVa, char* out, unsigned cap) {
    unsigned field = 0;
    if (!formVa || !ReadDword(formVa + kFormGameInfoField, &field)) { lstrcpynA(out, "-", cap); return; }
    lstrcpynA(out, (field == giVa) ? "1" : "0", cap);
}

void RenderSubstituteLine(unsigned slotIndex) {
    if (slotIndex >= kSubLinesMax) return;
    g_subLines[slotIndex][0] = '\0';
    g_subLinesReady[slotIndex] = false;
    char formGi[8];
    formGi[0] = '\0';
    FormGiText(g_formVa, g_giVa, formGi, sizeof(formGi));
    wsprintfA(g_subLines[slotIndex],
              "LOADING_ROWS SUBSTITUTE slot=%u type=%d row_index=%u substituted=0 slot=0x%08X "
              "gameinfo=0x%08X form=0x%08X form_gi=%s begin=0x%08X end=0x%08X mask=0x%08X",
              slotIndex, TypeForSlot(g_giVa, slotIndex), RowIndexForSlot(g_giVa, slotIndex),
              g_slotVa, g_giVa, g_formVa, formGi, g_stubPage, g_stubPage, g_trackedMask);
    g_subLinesReady[slotIndex] = true;
}

// ===========================================================================
// 9a. THE RUNTIME GUARD (G4) - the gate the stub calls on EVERY hit
// ===========================================================================
// It answers ONE question: may this slot's type be substituted right now? `1` = yes, `0` = no - and on
// `0` the stub puts back the type its own displaced `mov eax,[esi]` read and restores the entry flags,
// so the engine's own path is taken byte for byte.
//
// THE GAMEINFO CHECK IS `FormGameInfoOk()` - THE SAME FUNCTION, UNCHANGED, with the hook's own argument
// as its `giHint` (which is why it is declared here and defined in section 10).
bool FormGameInfoOk(unsigned giHint, char* why, unsigned whyCap);
//
// A session can be created or replaced after hook installation. At each
// hit, validate the GameInfo argument from the engine frame at [ebp+0xc].
//
// THE ORDER OF THE TWO CHECKS IS THE DESIGN. The slot index is read FIRST and the GameInfo is
// validated ONLY for a slot the mask names - i.e. exactly when a substitution is about to happen, and
// never for the host slot or the five mission-NPC rows (which must not produce a skip line: no
// substitution was ever intended for them).
//
// NOTHING IS WRITTEN ON ANY PATH: every read goes through `ReadDword`/`PageReadable` (an uncommitted
// page is a missing measurement, never a fault), the module's own counters and its own log line are
// the only state it touches, and the one substitution is the register `xor eax,eax` in the stub.
extern "C" unsigned __cdecl LpHitGate(unsigned slotVa, unsigned formVa, unsigned giVa) {
    ++g_hits;
    if (!g_installed || !slotVa) return 0u;

    // Which slot is this? The engine's own ESI is `&slot[i]`, and its index is the field the engine
    // itself reads at 0x004A1920 and the mapper reads. An uncommitted page is a skip, not a guess and
    // not a fault.
    unsigned index = 0;
    if (!ReadDword(slotVa + kSlotIndex, &index)) { ReportSkip("slot_index_unreadable"); return 0u; }
    if (index > kSlotIndexMax || !(g_trackedMask & (1u << index))) {
        // NOT CONFIGURED: the engine's own path, silently. This is the host slot and the five
        // mission-NPC rows, and vanilla behaviour is the whole requirement for them.
        return 0u;
    }

#if !defined(LSS_FINAL_STAND_RUNTIME)
    // Installed product builds use the frozen LSS session tuple; standalone builds
    // preserve the original slot-only behavior. A product row is substituted only for its
    // configured AI slot; VANILLA, SOLO and OPEN return through the native engine path.
    const char* productWhy = 0;
    LssSessionStateV1 productSnapshot;
    bool productSnapshotAccepted = false;
    if (!CurrentProductSlotAllowsAi(index, &productWhy, &productSnapshot,
                                    &productSnapshotAccepted)) {
        ReportProductSkip(productWhy ? productWhy : "product_session_refused");
        if (productSnapshotAccepted && productWhy &&
            lstrcmpA(productWhy, "product_slot_not_ai") == 0 &&
            index >= 1u && index <= 2u &&
            productSnapshot.phase == LSS_SESSION_FROZEN &&
            productSnapshot.generation != 0u &&
            productSnapshot.generation == productSnapshot.freeze_generation) {
            ReportBuilderProductRefusal(index, &productSnapshot, productWhy);
        }
        return 0u;
    }
#endif

    // ===========================================================================================
    // G8 - THE PARTICIPANT KIND. THE MASK NAMED THIS INDEX; THIS ASKS WHO IS IN
    // IT. The kind is the very dword the displaced `mov eax,[esi]` at 0x004A18DB loads (the window's
    // own bytes), so this adds NO read the stub has not already performed and NO new address - it
    // only makes the module look at the value before acting on it.
    //
    // IT RUNS *BEFORE* THE GAMEINFO CHECK, and that order is the design: this refusal is a fact about
    // the row's OWNER, needs no session object, and must not be masked by an unrelated GameInfo
    // failure (nor the other way round). A refusal here is a skipped substitution, not an install
    // refusal - `LpRefusals()` does not move - and `ReportKindSkip()` names it once and counts it.
    // ===========================================================================================
    unsigned kind = 0;
    if (!ReadDword(slotVa + kSlotType, &kind)) { ReportSkip("slot_kind_unreadable"); return 0u; }
    bool twoHumanRemoteAi = false;
#if defined(LSS_FINAL_STAND_RUNTIME)
    twoHumanRemoteAi = (kind == 4u);
#else
    if (g_productSessionRequired != 0u && productSnapshotAccepted &&
        index == 2u && productSnapshot.global_mode == LSS_MODE_AI &&
        productSnapshot.slots[0].kind == LSS_SLOT_HUMAN &&
        productSnapshot.slots[1].kind != LSS_SLOT_HUMAN && kind == 4u) {
        twoHumanRemoteAi = true;
    }
#endif
    if (!ParticipantIsLocalKind(kind) && !twoHumanRemoteAi) {
        ReportKindSkip(kWhyKindLive, (int)kind);
        return 0u;   // the engine's own path, byte for byte; nothing written
    }
#if defined(LSS_FINAL_STAND_RUNTIME)
    if (kind != kLocalCompanionKind && kind != 4u) return 0u;
#endif

    // CONFIGURED. Only now is the GameInfo the frame carries required to be usable.
    char why[64];
    why[0] = '\0';
    if (giVa < 0x00010000u) { ReportSkip("hook_gameinfo_absent"); return 0u; }
    if (g_logLockReady) EnterCriticalSection(&g_logLock);   // serialise the renderer and the counters
    if (!FormGameInfoOk(giVa, why, sizeof(why))) {
        if (g_logLockReady) LeaveCriticalSection(&g_logLock);
        ReportSkip(why[0] ? why : "gameinfo_unusable");
        return 0u;
    }
#if defined(LSS_FINAL_STAND_RUNTIME)
    lss::dow2::NativeLoadingParticipant participant{};
    if (!g_readLocalLoadingParticipant(giVa, slotVa, index, &participant, lss::dow2::LoadingCardRead::Seat) ||
        !participant.companionName) {
        if (g_logLockReady) LeaveCriticalSection(&g_logLock);
        return 0u;
    }
    // The substitution diagnostics use this builder's GameInfo.
    g_giVa = giVa;
#endif
    // THE GAMEINFO IS USABLE: record the substitution, render and log its line ONCE, and let the stub
    // substitute. `g_formVa`/`g_slotVa` are the hook's own frame and slot, so the line names the
    // objects the engine actually passed.
    g_formVa = formVa;
    g_slotVa = slotVa;
    ++g_substitutions;
    g_observedMask |= (1u << index);
#if !defined(LSS_FINAL_STAND_RUNTIME)
    if (g_productSessionRequired != 0u && productSnapshotAccepted &&
        productSnapshot.generation != 0u && productSnapshot.generation != g_subLinesGeneration) {
        for (unsigned i = 0u; i < kSubLinesMax; ++i) g_subLinesReady[i] = false;
        g_subLinesGeneration = productSnapshot.generation;
    }
#endif
    if (g_subLineBuilt) {
        if (!g_subLinesReady[index]) RenderSubstituteLine(index);
        if (g_subLinesReady[index]) LogRaw(g_subLines[index]);
    }
    if (g_logLockReady) LeaveCriticalSection(&g_logLock);
    return 1u;
}

// ===========================================================================
// 9b. SITE 2 - the gate its stub calls on EVERY hit
// ===========================================================================
// Same shape as G4 above: the gate answers ONE question (`1` = ours, `0` = the engine's own path),
// reads only through the page guard, writes nothing but this module's own counters and its own log,
// and applies the configured mask itself - so the emitted bytes carry no slot policy at all.
//
// Its reporting follows the module's existing "render once, then count" rule, because a site may fire
// far more often than once per slot: the first distinct event is rendered ONCE and everything after it
// is COUNTED, which is what the counters in the OBSERVED line are for.

// A BOUNDED, PAGE-GUARDED read of a UTF-16 string, for a log line only. At most 40 characters, stop
// at the terminator, keep 0x20..0x7E, replace anything else with `?`, and say `(unreadable)` when
// the page is not committed - a missing measurement, never a fault and never a fabricated string.
void WideTextForLog(unsigned va, char* out, unsigned cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!va) { lstrcpynA(out, "(null)", cap); return; }
    if (!PageReadable(va, 2u)) { lstrcpynA(out, "(unreadable)", cap); return; }
    unsigned n = 0;
    for (; n + 1u < cap && n < 40u; ++n) {
        unsigned char lo = 0, hi = 0;
        if (!ReadByte(va + n * 2u, &lo)) break;
        if (!ReadByte(va + n * 2u + 1u, &hi)) break;
        if (lo == 0u && hi == 0u) break;
        out[n] = (char)((hi == 0u && lo >= 0x20u && lo < 0x7Fu) ? lo : '?');
    }
    out[n] = '\0';
    if (n == 0u) lstrcpynA(out, "(empty)", cap);
}

// SITE 2's per-slot line, RENDERED ONCE at the first hit that names that slot with ARM A - so the
// hook path appends an already-rendered string and allocates nothing after that first hit. The
// renderer runs with `g_logLock` held by the gate.
const unsigned kNameLinesMax = kSlotIndexMax + 1u;
const unsigned kNameLineCap  = 256u;
char  g_nameLines[kNameLinesMax][kNameLineCap];
bool  g_nameLinesReady[kNameLinesMax];
unsigned g_nameLinesGeneration = 0u;
bool  g_nameLineBuilt = false;   // ARMED at install; the individual lines render lazily

void RenderNameLine(unsigned slotIndex, unsigned copyVa) {
    if (slotIndex >= kNameLinesMax) return;
    g_nameLines[slotIndex][0] = '\0';
    g_nameLinesReady[slotIndex] = false;
    unsigned namePtr = 0;
    if (!ReadDword(copyVa + kSlotCopyName, &namePtr)) namePtr = 0;
    char text[48];
    WideTextForLog(namePtr, text, sizeof(text));
    wsprintfA(g_nameLines[slotIndex],
              "LOADING_ROWS NAME slot=%u arm=ours text=\"%s\" copy=0x%08X name=0x%08X hits=%u "
              "mask=0x%08X",
              slotIndex, text, copyVa, namePtr, g_nameHits, g_trackedMask);
    g_nameLinesReady[slotIndex] = true;
}

#if defined(LSS_FINAL_STAND_RUNTIME)
bool LocalLoadingNameMatches(unsigned nameVa, const wchar_t* expected) {
    static_assert(sizeof(wchar_t) == 2u);
    constexpr unsigned kNameCapacity = 0x100u; // EDI at the verified copy site
    if (!expected || !expected[0]) return false;
    const size_t length = wcslen(expected);
    if (length >= kNameCapacity) return false;
    const unsigned bytes = (static_cast<unsigned>(length) + 1u) * sizeof(wchar_t);
    return nameVa <= 0xFFFFFFFFu - bytes && PageReadable(nameVa, bytes) &&
           memcmp(reinterpret_cast<const void*>(static_cast<ULONG_PTR>(nameVa)), expected, bytes) == 0;
}
#endif

// G7 - SITE 2's RUNTIME GUARD. `frameVa` is the hook's own EBP, so the by-value slot copy the name
// formatter dispatches on is at `frameVa+8` and THE SLOT INDEX AT `frameVa+0xA0` (section 2b: the
// copy ctor's own `mov [ebx+0x98],ecx` is what makes that address the index).
//
// THE ORDER IS THE DESIGN, exactly as in G4: the index is read and the configured mask applied
// FIRST, so a slot that is not ours is never asked about, never counted as a refusal and never
// logged more than once - and a type-1/4 row that is not ours keeps the engine's own localised
// difficulty name, byte for byte.
extern "C" unsigned __cdecl LpNameGate(unsigned frameVa) {
    ++g_nameHits;
    if (!g_installed || !frameVa) return 0u;

    unsigned index = 0;
    if (!ReadDword(frameVa + kSlotCopyIndex, &index)) { ReportNameSkip("slot_copy_unreadable"); return 0u; }
    if (index > kSlotIndexMax || !(g_trackedMask & (1u << index))) {
        ++g_nameVanilla;
        if (g_nameVanillaLogged == 0u) {
            g_nameVanillaLogged = 1u;
            g_nameLastSlot = index;
            Log("LOADING_ROWS NAME slot=%u arm=vanilla hits=%u vanilla=%u "
                "(the slot is NOT ours: the engine's own ARM B is replayed byte for byte, so the row "
                "keeps the localised difficulty name)",
                index, g_nameHits, g_nameVanilla);
        }
        return 0u;
    }

#if !defined(LSS_FINAL_STAND_RUNTIME)
    // The row-name callback is independent of the participant-type callback. Product builds
    // apply the same frozen per-slot AI predicate before reading the copied kind or
    // selecting a synthetic name. Standalone builds without the product key keep the default path.
    LssSessionStateV1 productSnapshot;
    ZeroMemory(&productSnapshot, sizeof(productSnapshot));
    bool productSnapshotAccepted = false;
    if (g_productSessionRequired != 0u) {
        const char* productWhy = 0;
        if (!CurrentProductSlotAllowsAi(index, &productWhy, &productSnapshot,
                                        &productSnapshotAccepted)) {
            ReportNameProductSkip(productWhy ? productWhy : "product_session_refused");
            return 0u; // the name stub takes the engine's native localized-name ARM B
        }
    }
#endif

    // ===========================================================================================
    // G8 AT SITE 2 - THE SAME QUESTION ABOUT THE SAME FIELD, read from the object THIS site owns:
    // the by-value copy, whose `+0x00` is the live slot's participant kind (the copy ctor's own
    // `mov eax,[esi] ; mov [ebx],eax` at 0x0040DFCA, pinned by `kCopyCtorTypeVa`). The formatter
    // itself dispatches on this very dword, so reading it here is reading the engine's own input.
    //
    // It runs BEFORE the name-pointer check, for the same reason as at site 1: a row another machine
    // owns must be refused for THAT reason, named `copy_participant_not_local`, and must never be
    // reported as a mere unreadable-name event. On refusal the stub replays the engine's own ARM B
    // verbatim - the localised difficulty name - so the peer's row is byte-for-byte vanilla.
    // ===========================================================================================
    unsigned kind = 0;
    if (!ReadDword(frameVa + kSlotCopyType, &kind)) { ReportNameSkip("slot_copy_kind_unreadable"); return 0u; }
    bool twoHumanRemoteAi = false;
#if defined(LSS_FINAL_STAND_RUNTIME)
    twoHumanRemoteAi = (kind == 4u);
#else
    if (g_productSessionRequired != 0u && productSnapshotAccepted &&
        index == 2u && productSnapshot.global_mode == LSS_MODE_AI &&
        productSnapshot.slots[0].kind == LSS_SLOT_HUMAN &&
        productSnapshot.slots[1].kind != LSS_SLOT_HUMAN && kind == 4u) {
        twoHumanRemoteAi = true;
    }
#endif
    if (!ParticipantIsLocalKind(kind) && !twoHumanRemoteAi) {
        ReportNameKindSkip(kWhyKindCopy, (int)kind);
        return 0u;
    }
#if defined(LSS_FINAL_STAND_RUNTIME)
    if (kind != kLocalCompanionKind && kind != 4u) return 0u;
#endif

    // OURS - and ARM A's own `push [ebp+0xc]` hands `wcscpy_s` a pointer this module must have
    // proved usable FIRST: a system call on an uncommitted page is a crash, and the module's rule is
    // that a missing page is a MEASUREMENT. When it is unusable the ARM is WITHHELD (named, once)
    // and the engine's own ARM B runs - never a write, never a fault.
    unsigned namePtr = 0;
    if (!ReadDword(frameVa + kSlotCopyName, &namePtr) || namePtr < 0x00010000u ||
        !PageReadable(namePtr, 2u)) {
        ReportNameSkip("slot_name_unreadable");
        return 0u;
    }
#if defined(LSS_FINAL_STAND_RUNTIME)
    lss::dow2::NativeLoadingParticipant participant{};
    if (!g_readLocalLoadingParticipant(0u, 0u, index, &participant, lss::dow2::LoadingCardRead::Seat) ||
        !participant.companionName) return 0u;
    if (!LocalLoadingNameMatches(namePtr, participant.companionName)) {
        ReportNameSkip("local_companion_name_mismatch");
        return 0u;
    }
#endif
    if (g_logLockReady) EnterCriticalSection(&g_logLock);
    ++g_nameOurs;
    g_nameObservedMask |= (1u << index);
#if !defined(LSS_FINAL_STAND_RUNTIME)
    if (g_productSessionRequired != 0u && productSnapshotAccepted &&
        productSnapshot.generation != 0u && productSnapshot.generation != g_nameLinesGeneration) {
        for (unsigned i = 0u; i < kNameLinesMax; ++i) g_nameLinesReady[i] = false;
        g_nameLinesGeneration = productSnapshot.generation;
    }
#endif
    if (g_nameLineBuilt) {
        if (!g_nameLinesReady[index]) RenderNameLine(index, frameVa);
        if (g_nameLinesReady[index]) LogRaw(g_nameLines[index]);
    }
    if (g_logLockReady) LeaveCriticalSection(&g_logLock);
    return 1u;
}

#if !defined(LSS_FINAL_STAND_RUNTIME)
volatile LONG g_hostCardAppliedLogged = 0;
volatile LONG g_hostCardRefusedLogged = 0;
volatile LONG g_hostCardNoMatchDetailLogged = 0;

bool AddHostCardOffset(unsigned base, unsigned offset, unsigned* out) {
    if (!base || !out || base > 0xFFFFFFFFu - offset) return false;
    *out = base + offset;
    return true;
}

bool ResolveNativeType7HeroId(unsigned key, unsigned* hero, unsigned* pageCount) {
    return lss::dow2::ResolveNativeType7HeroId(ModuleBase(), key, hero, pageCount);
}

bool ReadHostCardSelectionPosition(unsigned* positionOut, unsigned* heroIdOut,
                                   unsigned* selectedOut, unsigned* sbpOut,
                                   unsigned* type7CountOut, const char** reasonOut) {
    if (reasonOut) *reasonOut = "selection_unavailable";
    if (!positionOut || !heroIdOut || !selectedOut || !sbpOut || !type7CountOut) {
        if (reasonOut) *reasonOut = "selection_output_missing";
        return false;
    }
    const unsigned base = ModuleBase();
    if (!base || base > 0xFFFFFFFFu - (kHostSelectionGlobalVa - kImageBase)) {
        if (reasonOut) *reasonOut = "selection_global_address_invalid";
        return false;
    }
    const unsigned globalVa = base + (kHostSelectionGlobalVa - kImageBase);
    unsigned manager = 0u, container = 0u, begin = 0u, end = 0u, selected = 0u, sbp = 0u;
    unsigned validVa = 0u, containerVa = 0u, beginVa = 0u, endVa = 0u, selectedVa = 0u;
    unsigned char valid = 0u;
    if (!ReadDword(globalVa, &manager) || manager < 0x10000u ||
        !PageReadable(manager, 0x14u)) {
        if (reasonOut) *reasonOut = "selection_manager_unreadable";
        return false;
    }
    if (!AddHostCardOffset(manager, kHostSelectionManagerValidOffset, &validVa) ||
        !ReadByte(validVa, &valid) || valid != 1u) {
        if (reasonOut) *reasonOut = "selection_manager_invalid";
        return false;
    }
    if (!AddHostCardOffset(manager, kHostSelectionManagerContainerOffset, &containerVa) ||
        !ReadDword(containerVa, &container) || container < 0x10000u ||
        !PageReadable(container, 0x10u)) {
        if (reasonOut) *reasonOut = "selection_container_unreadable";
        return false;
    }
    if (!AddHostCardOffset(container, kHostSelectionCatalogueBeginOffset, &beginVa) ||
        !AddHostCardOffset(container, kHostSelectionCatalogueEndOffset, &endVa) ||
        !AddHostCardOffset(container, kHostSelectionContainerSelectedOffset, &selectedVa) ||
        !ReadDword(beginVa, &begin) || !ReadDword(endVa, &end) ||
        !ReadDword(selectedVa, &selected) || begin < 0x10000u || selected < 0x10000u ||
        begin > end || (begin & 3u) != 0u || (end & 3u) != 0u ||
        ((end - begin) % kHostSelectionCatalogueStride) != 0u) {
        if (reasonOut) *reasonOut = "selection_catalogue_bounds_invalid";
        return false;
    }
    const unsigned count = (end - begin) / kHostSelectionCatalogueStride;
    const unsigned span = count * kHostSelectionCatalogueStride;
    if (count != kHostSelectionCatalogueCount || begin > 0xFFFFFFFFu - span ||
        !PageReadable(begin, span)) {
        if (reasonOut) *reasonOut = "selection_catalogue_shape_unreadable";
        return false;
    }
    if (!ReadDword(selected, &sbp) || sbp < 0x10000u || !PageReadable(sbp, 4u)) {
        if (reasonOut) *reasonOut = "selection_record_sbp_unreadable";
        return false;
    }

    unsigned found = 0xFFFFFFFFu;
    for (unsigned i = 0u; i < count; ++i) {
        unsigned entry = 0u;
        if (!ReadDword(begin + i * kHostSelectionCatalogueStride, &entry)) {
            if (reasonOut) *reasonOut = "selection_catalogue_entry_unreadable";
            return false;
        }
        if (entry == selected) {
            if (found != 0xFFFFFFFFu) {
                if (reasonOut) *reasonOut = "selection_pointer_ambiguous";
                return false;
            }
            found = i;
        }
    }
    if (found == 0xFFFFFFFFu) {
        if (reasonOut) *reasonOut = "selection_pointer_not_in_catalogue";
        return false;
    }

    unsigned heroId = 0u, type7Count = 0u;
    lss::dow2::HostCardType7Diagnostics type7Diagnostics;
    const char* mappingWhy = 0;
    if (!lss::dow2::ResolveNativeType7HeroId(base, sbp, &heroId, &type7Count,
                                          &type7Diagnostics, &mappingWhy)) {
        if (mappingWhy && lstrcmpA(mappingWhy, "type7_sbp_no_match") == 0 &&
            InterlockedCompareExchange(&g_hostCardNoMatchDetailLogged, 1, 0) == 0) {
            unsigned managerAgain = 0u, containerAgain = 0u, beginAgain = 0u;
            unsigned endAgain = 0u, selectedAgain = 0u, sbpAgain = 0u, entryAgain = 0u;
            unsigned char validAgain = 0u;
            const bool selectionStable = ReadDword(globalVa, &managerAgain) &&
                ReadByte(validVa, &validAgain) && ReadDword(containerVa, &containerAgain) &&
                ReadDword(beginVa, &beginAgain) && ReadDword(endVa, &endAgain) &&
                ReadDword(selectedVa, &selectedAgain) && ReadDword(selected, &sbpAgain) &&
                ReadDword(begin + found * kHostSelectionCatalogueStride, &entryAgain) &&
                managerAgain == manager && validAgain == valid && containerAgain == container &&
                beginAgain == begin && endAgain == end && selectedAgain == selected &&
                sbpAgain == sbp && entryAgain == selected;
            Log("LOADING_ROWS HOST_CARD_IDENTITY_PAGE_KEY_SCAN_V1 schema=1 why=type7_sbp_no_match selector_ordinal=%u selector_count=%u selection_stable=%u container=0x%08X catalogue_begin=0x%08X catalogue_end=0x%08X selected_record=0x%08X selected_sbp_candidate=0x%08X group=0x%08X page_begin=0x%08X page_end=0x%08X page_count=%u page_keys_read=%u page_key_matches=%u page_samples=%u samples_omitted=%u",
                found, count, selectionStable ? 1u : 0u, container, begin, end,
                selected, sbp, type7Diagnostics.group,
                type7Diagnostics.pageBegin, type7Diagnostics.pageEnd,
                type7Diagnostics.pageCount, type7Diagnostics.pageKeysRead,
                type7Diagnostics.matches, type7Diagnostics.sampleCount,
                type7Diagnostics.samplesOmitted);
            for (unsigned sampleIndex = 0u;
                 sampleIndex < type7Diagnostics.sampleCount; ++sampleIndex) {
                const lss::dow2::HostCardType7PageSample* sample =
                    &type7Diagnostics.samples[sampleIndex];
                Log("LOADING_ROWS HOST_CARD_IDENTITY_PAGE_KEY_SCAN_V1_PAGE page_index=%u page_key=0x%08X",
                    sample->pageIndex, sample->pageKey);
            }
        }
        if (reasonOut) *reasonOut = mappingWhy ? mappingWhy : "type7_mapping_unavailable";
        return false;
    }

    // Re-read every selection anchor used above. A changed page/vector/selection is pass-through.
    unsigned managerAgain = 0u, containerAgain = 0u, beginAgain = 0u, endAgain = 0u;
    unsigned selectedAgain = 0u, sbpAgain = 0u, entryAgain = 0u;
    unsigned char validAgain = 0u;
    if (!ReadDword(globalVa, &managerAgain) ||
        !ReadByte(validVa, &validAgain) ||
        !ReadDword(containerVa, &containerAgain) ||
        !ReadDword(beginVa, &beginAgain) || !ReadDword(endVa, &endAgain) ||
        !ReadDword(selectedVa, &selectedAgain) || !ReadDword(selected, &sbpAgain) ||
        !ReadDword(begin + found * kHostSelectionCatalogueStride, &entryAgain) ||
        managerAgain != manager || validAgain != valid || containerAgain != container ||
        beginAgain != begin || endAgain != end || selectedAgain != selected ||
        sbpAgain != sbp || entryAgain != selected) {
        if (reasonOut) *reasonOut = "selection_changed_during_read";
        return false;
    }
    *positionOut = found;
    *heroIdOut = heroId;
    *selectedOut = selected;
    *sbpOut = sbp;
    *type7CountOut = type7Count;
    if (reasonOut) *reasonOut = "native_selection_stable";
    return true;
}

void LogHostCardRefusal(const char* reason, unsigned originalHeroId, unsigned generation,
                        unsigned mode) {
    if (InterlockedCompareExchange(&g_hostCardRefusedLogged, 1, 0) != 0) return;
    Log("LOADING_ROWS HOST_CARD_IDENTITY applied=0 why=%s original=%u generation=%u mode=%u",
        reason ? reason : "selection_unavailable", originalHeroId, generation, mode);
}
#endif

extern "C" unsigned __cdecl LpHostCardIdentity(unsigned slotVa, unsigned originalHeroId) {
#if defined(LSS_FINAL_STAND_RUNTIME)
    if (!g_installed || !slotVa) return originalHeroId;
    unsigned slotIndex = 0u;
    lss::dow2::NativeLoadingParticipant participant{};
    if (!ReadDword(slotVa + kSlotIndex, &slotIndex) ||
        !g_readLocalLoadingParticipant(0u, slotVa, slotIndex, &participant, lss::dow2::LoadingCardRead::DrawPortrait) ||
        !participant.hasHeroId)
        return originalHeroId;
    return participant.heroId;
#else
    if (!g_installed || !slotVa || g_productSessionRequired != 1u) return originalHeroId;
    unsigned kind = 0u, slotIndex = 0u;
    if (!ReadDword(slotVa + kSlotType, &kind) || !ReadDword(slotVa + kSlotIndex, &slotIndex) ||
        (kind != 0u && kind != 3u) || slotIndex > 2u) return originalHeroId;

    LssSessionStateV1 session;
    const char* sessionWhy = 0;
    if (!LssCurrentProductSessionAllowsWritesV1(1u, &session, &sessionWhy)) {
        LogHostCardRefusal(sessionWhy, originalHeroId, 0u, 0u);
        return originalHeroId;
    }
    if ((session.global_mode != LSS_MODE_SOLO && session.global_mode != LSS_MODE_AI) ||
        session.start_kind != LSS_START_LOCAL) {
        LogHostCardRefusal("session_not_local_solo_or_ai", originalHeroId,
                           session.generation, session.global_mode);
        return originalHeroId;
    }

    unsigned selectedPosition = 0u, selectedHeroId = 0u, selectedRecord = 0u, selectedSbp = 0u;
    unsigned type7Count = 0u;
    const char* selectionWhy = 0;
    bool frozenParty = false;
#if defined(LSS_UNIFIED_RUNTIME)
    frozenParty = session.global_mode == LSS_MODE_AI && session.slots[0].kind == LSS_SLOT_HUMAN;
    if (frozenParty) {
        const unsigned expectedGuests = session.slots[1].kind == LSS_SLOT_HUMAN ? 2u : 1u;
        if (slotIndex > expectedGuests) return originalHeroId;
        lss::runtime::LastStandInterfaceProviderLease lease;
        const auto query = lease.available() ? lease.providers().query_multi_human_open_ai_heroes : nullptr;
        unsigned count = 0u, hostHero = 0u, guestHeroes[2] = {}, hostLo = 0u, hostHi = 0u;
        unsigned guestLo[2] = {}, guestHi[2] = {};
        if (!query || !query(&count, &hostHero, guestHeroes, &hostLo, &hostHi, guestLo, guestHi) ||
            count != expectedGuests) return originalHeroId;
        const unsigned hero = slotIndex == 0u ? hostHero : guestHeroes[slotIndex - 1u];
        if (!lss::ui::ResolveLssHeroRosterEntry(hero, &selectedPosition, &selectedSbp) ||
            !lss::dow2::ResolveNativeType7HeroId(ModuleBase(), selectedSbp, &selectedHeroId, &type7Count))
            return originalHeroId;
    }
#endif
    if (!frozenParty) {
        if (kind != 0u || slotIndex != 0u) return originalHeroId;
        if (!ReadHostCardSelectionPosition(&selectedPosition, &selectedHeroId, &selectedRecord,
                                           &selectedSbp, &type7Count, &selectionWhy)) {
            LogHostCardRefusal(selectionWhy, originalHeroId, session.generation, session.global_mode);
            return originalHeroId;
        }
    }
    LssSessionStateV1 sessionAgain;
    const char* sessionAgainWhy = 0;
    if (!LssCurrentProductSessionAllowsWritesV1(1u, &sessionAgain, &sessionAgainWhy) ||
        sessionAgain.generation != session.generation ||
        sessionAgain.freeze_generation != session.freeze_generation ||
        sessionAgain.global_mode != session.global_mode ||
        sessionAgain.start_kind != session.start_kind) {
        LogHostCardRefusal(sessionAgainWhy ? sessionAgainWhy : "session_changed_during_read",
                           originalHeroId, session.generation, session.global_mode);
        return originalHeroId;
    }
    if (InterlockedCompareExchange(&g_hostCardAppliedLogged, 1, 0) == 0) {
        Log("LOADING_ROWS HOST_CARD_IDENTITY_V2 applied=1 schema=2 mode=%u generation=%u slot=%u original=%u "
            "selected_catalogue_ordinal=%u selected_record=0x%08X selected_sbp=0x%08X "
            "mapped_hero_id=%u type7_count=%u "
            "source=native_type7_page_key_match (display register only)",
            session.global_mode, session.generation, slotIndex, originalHeroId, selectedPosition,
            selectedRecord, selectedSbp, selectedHeroId, type7Count);
    }
    return selectedHeroId;
#endif
}

#if defined(LSS_FINAL_STAND_RUNTIME)
// Use the same row-builder tail as LSS. The companion clips have no timeline
// stop and would loop while the engine updates the host's progress.
constexpr unsigned kBuilderPanelVa = 0x004A1848u;
constexpr unsigned char kBuilderPanelBytes[] = {0x8B, 0x5D, 0x08, 0x8B, 0x4B, 0x58};
constexpr unsigned kBuilderRowsVa = 0x004A18A2u;
constexpr unsigned char kBuilderRowsBytes[] = {0x8D, 0x7B, 0x6C, 0xC7, 0x45, 0x08, 0x08, 0x00, 0x00, 0x00};
constexpr unsigned kCompleteSiteVa = 0x004A1997u;
constexpr unsigned char kCompleteSiteBytes[] = {0x8B, 0x4B, 0x60, 0x32, 0xC0};
constexpr unsigned kCompleteResumeVa = kCompleteSiteVa + sizeof(kCompleteSiteBytes);
constexpr unsigned char kCompleteResumeBytes[] = {0xE8, 0xAF, 0x3A, 0x1E, 0x00};
constexpr unsigned kSetMemberFrameLabelVa = 0x006869A0u;
constexpr unsigned char kSetMemberFrameLabelHead[] = {
    0x6A, 0xFF, 0x68, 0x88, 0xDD, 0xEC, 0x00, 0x64, 0xA1, 0x00, 0x00, 0x00
};

constexpr unsigned kLoadingPanelVtable = 0x0109865Cu;
constexpr unsigned kHostBar = 0x148u;
constexpr unsigned kLoadingRowBase = 0x6Cu;
constexpr unsigned kLoadingRowStride = 0x18u;
constexpr unsigned kLoadingRowBar = 0x04u;
constexpr unsigned kLoadingRowPortrait = 0x08u;
constexpr unsigned kLoadingRowRoleText = 0x0Cu;
constexpr unsigned kLoadingRowSlot = 0x14u;
constexpr unsigned kLoadingMemberVtable = 0x010BB1B0u;
constexpr unsigned kLoadingImageVtable = 0x010BB1ECu;
constexpr unsigned kLoadingTextVtable = 0x010BB2E8u;
constexpr unsigned kLoadingMemberOwner = 0x04u;
constexpr unsigned kLoadingMemberPath = 0x08u;
constexpr unsigned kLoadingMemberVisible = 0x209u;
constexpr unsigned kLoadingSlotTeam = 0x58u;
constexpr unsigned kLoadingColourPassVa = 0x004A03C4u;
constexpr unsigned char kLoadingColourPassHead[] = {0x55, 0x8B, 0xEC, 0x51, 0x51, 0x66, 0xF7, 0, 0x80, 0x07};

bool LoadingMemberBelongsToPanel(unsigned member, unsigned panel, unsigned expectedVtable) {
    unsigned vtable = 0u, owner = 0u;
    return ReadDword(member, &vtable) && vtable == expectedVtable &&
           ReadDword(member + kLoadingMemberOwner, &owner) && owner == panel;
}

unsigned ReadVisibleCompanionBar(unsigned panel, unsigned row, unsigned rowIndex, unsigned gameInfo,
                                 unsigned slots, unsigned count) {
    unsigned index = 0u, member = 0u, bar = 0u, localBar = 0u;
    unsigned char visible = 0u;
    if (!ReadDword(row + kLoadingRowSlot, &index) || index == 0u || index >= count ||
        !(g_trackedMask & (1u << index)) ||
        !ReadDword(row, &member) || !member ||
        !ReadByte(member + kLoadingMemberVisible, &visible) || !visible ||
        !ReadDword(panel + kHostBar, &localBar) || !ReadDword(row + kLoadingRowBar, &bar) || bar == localBar ||
        !LoadingMemberBelongsToPanel(bar, panel, kLoadingMemberVtable)) return 0u;

    lss::dow2::NativeLoadingParticipant participant{};
    if (!g_readLocalLoadingParticipant(gameInfo, slots + index * kSlotStride, index, &participant,
                                       lss::dow2::LoadingCardRead::Seat) ||
        !participant.companionName) return 0u;

    char expectedPath[] = "/mp_mc/mp_status_slot_00/loading_bar";
    expectedPath[sizeof("/mp_mc/mp_status_slot_0") - 1u] = static_cast<char>('0' + rowIndex);
    return BytesMatch(bar + kLoadingMemberPath, reinterpret_cast<const unsigned char*>(expectedPath),
                      sizeof(expectedPath)) ? bar : 0u;
}

bool ReadLoadingSeats(unsigned panel, unsigned gameInfo, unsigned* slots, unsigned* count) {
    unsigned vtable = 0u;
    return g_installed && panel && gameInfo &&
        ReadDword(panel, &vtable) && vtable == kLoadingPanelVtable &&
        ReadDword(gameInfo + kGiSlotCount, count) && *count && *count <= kSlotCountMax &&
        ReadDword(gameInfo + kGiSlotArray, slots) && PageReadable(*slots, *count * kSlotStride);
}

void UseAllyLoadingColour(unsigned panel, unsigned row, unsigned gameInfo, unsigned team) {
    unsigned roleText = 0u;
    if (!ReadDword(row + kLoadingRowRoleText, &roleText) ||
        !LoadingMemberBelongsToPanel(roleText, panel, kLoadingTextVtable)) return;
    // The native paint routine consumes only the slot's team field. Give the
    // companion the local human's colour via a temporary display input.
    unsigned displaySlot[kSlotStride / sizeof(unsigned)] = {};
    displaySlot[kLoadingSlotTeam / sizeof(unsigned)] = team;
    asm volatile("call *%[paint]" : "+a"(gameInfo)
                 : "S"(displaySlot), "D"(row), [paint] "r"(kLoadingColourPassVa)
                 : "ecx", "edx", "cc", "memory");
}

void __attribute__((force_align_arg_pointer)) __cdecl CompleteLocalLoadingBars(unsigned panel, unsigned gameInfo) {
    unsigned count = 0u, slots = 0u;
    if (!ReadLoadingSeats(panel, gameInfo, &slots, &count)) return;

    unsigned localTeam = UINT_MAX;
    for (unsigned index = 0u; index < count; ++index) {
        const unsigned seat = slots + index * kSlotStride;
        unsigned kind = 0u;
        if (ReadDword(seat + kSlotType, &kind) && (kind == 0u || kind == 2u) &&
            ReadDword(seat + kLoadingSlotTeam, &localTeam)) break;
    }

    using SetMemberFrameLabel = void (__stdcall *)(void*, const char*, const char*, int);
    const auto setFrame = reinterpret_cast<SetMemberFrameLabel>(kSetMemberFrameLabelVa);
    for (unsigned i = 0u; i < kSlotCountMax; ++i) {
        const unsigned row = panel + kLoadingRowBase + i * kLoadingRowStride;
        const unsigned bar = ReadVisibleCompanionBar(panel, row, i, gameInfo, slots, count);
        if (!bar) continue;
        setFrame(reinterpret_cast<void*>(bar), reinterpret_cast<const char*>(bar + kLoadingMemberPath), "complete", 0);
        if (localTeam <= 1u) UseAllyLoadingColour(panel, row, gameInfo, localTeam);
    }
}

constexpr unsigned kCompleteStubGateCall = 6u;
constexpr unsigned kCompleteStubReplay = 16u;
constexpr unsigned kCompleteStubJump = kCompleteStubReplay + sizeof(kCompleteSiteBytes);
constexpr unsigned char kCompleteStubCode[] = {
    0x9C, 0x60,                // save flags and registers
    0xFF, 0x75, 0x0C,          // push [ebp+0x0c], the builder's GameInfo
    0x53,                      // push EBX, the loading panel
    0xE8, 0, 0, 0, 0,          // CompleteLocalLoadingBars(panel, gameInfo)
    0x83, 0xC4, 0x08,          // drop the cdecl arguments
    0x61, 0x9D,                // restore registers and flags
    0, 0, 0, 0, 0,             // replay the displaced native instructions
    0xE9, 0, 0, 0, 0           // resume the row builder's native call
};

unsigned CompleteGateVa() { return reinterpret_cast<unsigned>(&CompleteLocalLoadingBars); }

unsigned BuildCompleteStub(unsigned char* out, unsigned va, unsigned) {
    memcpy(out, kCompleteStubCode, sizeof(kCompleteStubCode));
    memcpy(out + kCompleteStubReplay, kCompleteSiteBytes, sizeof(kCompleteSiteBytes));
    PutRel32(out, kCompleteStubGateCall, va, CompleteGateVa());
    PutRel32(out, kCompleteStubJump, va, kCompleteResumeVa);
    return sizeof(kCompleteStubCode);
}

bool CompleteStubFieldsConsistent(const unsigned char* stub, unsigned va, unsigned) {
    constexpr unsigned afterCall = kCompleteStubGateCall + 5u;
    return memcmp(stub, kCompleteStubCode, kCompleteStubGateCall + 1u) == 0 &&
           Rel32Target(stub, kCompleteStubGateCall, va) == CompleteGateVa() &&
           memcmp(stub + afterCall, kCompleteStubCode + afterCall, kCompleteStubReplay - afterCall) == 0 &&
           memcmp(stub + kCompleteStubReplay, kCompleteSiteBytes, sizeof(kCompleteSiteBytes)) == 0 &&
           stub[kCompleteStubJump] == 0xE9 &&
           Rel32Target(stub, kCompleteStubJump, va) == kCompleteResumeVa;
}

bool CompleteSignatureOk(char* why, unsigned whyCap) {
    if (BytesMatch(kBuilderPanelVa, kBuilderPanelBytes, sizeof(kBuilderPanelBytes)) &&
        BytesMatch(kBuilderRowsVa, kBuilderRowsBytes, sizeof(kBuilderRowsBytes)) &&
        BytesMatch(kCompleteSiteVa, kCompleteSiteBytes, sizeof(kCompleteSiteBytes)) &&
        BytesMatch(kCompleteResumeVa, kCompleteResumeBytes, sizeof(kCompleteResumeBytes)) &&
        BytesMatch(kSetMemberFrameLabelVa, kSetMemberFrameLabelHead, sizeof(kSetMemberFrameLabelHead)) &&
        BytesMatch(kLoadingColourPassVa, kLoadingColourPassHead, sizeof(kLoadingColourPassHead))) return true;
    lstrcpynA(why, "loading_completion_bytes", whyCap);
    return false;
}

// The multiplayer refresh searches network progress by slot. A companion
// has no progress to report, and going through that loop can hide its row
// or reset the completed frame. Leave its already-built local widget alone.
constexpr unsigned kProgressSiteVa = 0x004A1188u;
constexpr unsigned char kProgressSiteBytes[] = {0x8B, 0x94, 0x24, 0x90, 0, 0, 0};
constexpr unsigned kProgressResumeVa = kProgressSiteVa + sizeof(kProgressSiteBytes);
constexpr unsigned char kProgressResumeBytes[] = {0x8B, 0x84, 0x24, 0x88, 0, 0, 0};
constexpr unsigned kAdvanceRowVa = 0x004A1209u;
constexpr unsigned char kAdvanceRowBytes[] = {0x83, 0xC6, 0x18, 0xFF, 0x4C, 0x24, 0x10};

void RefreshPendingLoadingPortrait(unsigned panel, unsigned row, unsigned gameInfo, unsigned slots, unsigned count) {
    unsigned index = 0u;
    if (!ReadDword(row + kLoadingRowSlot, &index) || index >= count) return;
    const unsigned seat = slots + index * kSlotStride;
    lss::dow2::NativeLoadingParticipant participant{};
    if (!g_readLocalLoadingParticipant(gameInfo, seat, index, &participant, lss::dow2::LoadingCardRead::RetryPortrait))
        return;
    unsigned member = 0u, image = 0u, text = 0u;
    unsigned char visible = 0u;
    if (!ReadDword(row, &member) || !LoadingMemberBelongsToPanel(member, panel, kLoadingMemberVtable) ||
        !ReadByte(member + kLoadingMemberVisible, &visible) || !visible ||
        !ReadDword(row + kLoadingRowPortrait, &image) || !LoadingMemberBelongsToPanel(image, panel, kLoadingImageVtable) ||
        !ReadDword(row + kLoadingRowRoleText, &text) || !LoadingMemberBelongsToPanel(text, panel, kLoadingTextVtable))
        return;
    // This is the row builder's own portrait and title draw. It reads the
    // current seat through LpHostCardIdentity and leaves progress untouched.
    using DrawRowDetails = void (__stdcall *)(unsigned, unsigned);
    reinterpret_cast<DrawRowDetails>(kRowDetailsFnVa)(seat, row);
}

unsigned __attribute__((force_align_arg_pointer)) __cdecl KeepCompanionLoadingBar(unsigned panel, unsigned row) {
    if (row < panel || row - panel < kLoadingRowBase) return 0u;
    const unsigned offset = row - panel - kLoadingRowBase;
    if (offset % kLoadingRowStride != 0u || offset / kLoadingRowStride >= kSlotCountMax) return 0u;

    unsigned state = 0u, slots = 0u, count = 0u;
    if (!ReadDword(kGiGlobalChain, &state) || !state || state > UINT_MAX - kGiGlobalOffset) return 0u;
    const unsigned gameInfo = state + kGiGlobalOffset;
    if (!ReadLoadingSeats(panel, gameInfo, &slots, &count)) return 0u;
    RefreshPendingLoadingPortrait(panel, row, gameInfo, slots, count);
    return ReadVisibleCompanionBar(panel, row, offset / kLoadingRowStride, gameInfo, slots, count) != 0u;
}

constexpr unsigned kProgressGateCall = 4u;
constexpr unsigned kProgressReplay = 18u;
constexpr unsigned kProgressJump = kProgressReplay + sizeof(kProgressSiteBytes);
constexpr unsigned kAdvanceJump = kProgressJump + 7u;
constexpr unsigned char kProgressStubCode[] = {
    0x9C, 0x60,                         // save flags and registers
    0x56, 0x53,                         // push ESI (row), EBX (panel)
    0xE8, 0, 0, 0, 0,                   // KeepCompanionLoadingBar
    0x83, 0xC4, 0x08, 0x85, 0xC0,       // discard arguments and test the result
    0x75, 0x0E,                         // advance past a locally owned companion
    0x61, 0x9D,                         // restore the native state's flags and registers
    0, 0, 0, 0, 0, 0, 0,                // original row lookup instruction
    0xE9, 0, 0, 0, 0,                   // continue looking up human loading progress
    0x61, 0x9D,                         // restore state for the next native row
    0xE9, 0, 0, 0, 0                    // advance row
};
static_assert(kAdvanceJump + 5u == sizeof(kProgressStubCode));

unsigned ProgressGateVa() { return reinterpret_cast<unsigned>(&KeepCompanionLoadingBar); }

unsigned BuildProgressStub(unsigned char* out, unsigned va, unsigned) {
    memcpy(out, kProgressStubCode, sizeof(kProgressStubCode));
    memcpy(out + kProgressReplay, kProgressSiteBytes, sizeof(kProgressSiteBytes));
    PutRel32(out, kProgressGateCall, va, ProgressGateVa());
    PutRel32(out, kProgressJump, va, kProgressResumeVa);
    PutRel32(out, kAdvanceJump, va, kAdvanceRowVa);
    return sizeof(kProgressStubCode);
}

bool ProgressStubFieldsConsistent(const unsigned char* stub, unsigned va, unsigned mask) {
    unsigned char expected[sizeof(kProgressStubCode)];
    BuildProgressStub(expected, va, mask);
    return memcmp(stub, expected, sizeof(expected)) == 0;
}

bool ProgressSignatureOk(char* why, unsigned whyCap) {
    if (BytesMatch(kProgressSiteVa, kProgressSiteBytes, sizeof(kProgressSiteBytes)) &&
        BytesMatch(kProgressResumeVa, kProgressResumeBytes, sizeof(kProgressResumeBytes)) &&
        BytesMatch(kAdvanceRowVa, kAdvanceRowBytes, sizeof(kAdvanceRowBytes))) return true;
    lstrcpynA(why, "loading_online_progress_bytes", whyCap);
    return false;
}
#endif

// Extra sites share the install-time signature checks, hit-time gates, page
// probe, writer, post-write read-back, restore and unload paths.
bool WriteCode(void* dst, const void* src, unsigned len);
bool SitePatchable(unsigned va, unsigned len, char* why, unsigned whyCap);

struct LpExtraSite {
    const char* tag;                                  // the log's own word for the site
    const char* runtimeGuard;                         // the site's own runtime predicate
    const char* hint;                                 // where the gate gets its live input
    unsigned va, steal, resumeVa, stubLen;
    const unsigned char* window;                      // the pinned window bytes (the RESTORE source)
    bool     (*signature)(char* why, unsigned whyCap);          // G2's static half for this site
    unsigned (*build)(unsigned char* out, unsigned va, unsigned mask);          // the emitter
    bool     (*stubOk)(const unsigned char* stub, unsigned va, unsigned mask);  // its field check
    unsigned (*gateVa)();                                       // the gate the stub calls
    void* mem; unsigned page;
    unsigned char saved[kSiteStealMax];
    bool armed, savedValid;
};

bool NameSignatureOk(char* why, unsigned whyCap);
bool HostCardSignatureOk(char* why, unsigned whyCap);
unsigned NameGateVaFn() { return (unsigned)(ULONG_PTR)&LpNameGate; }

LpExtraSite g_extra[kExtraSiteCount] = {
    { "name", "name_slot_copy", "hook_frame+0xA0",
      kNameSiteVa, kNameSiteSteal, kNameResumeVa, kNameStubLen, kNameSiteBytes,
      NameSignatureOk, BuildNameStub, NameStubFieldsConsistent, NameGateVaFn, 0, 0, { 0 }, false, false },
    { "host_card_identity", "frozen_local_host_selection", "slot0+0x1C_to_ESI",
      kHostCardSiteVa, kHostCardSiteSteal, kHostCardResumeVa, kHostCardStubLen, kHostCardSiteBytes,
      HostCardSignatureOk, BuildHostCardStub, HostCardStubFieldsConsistent, HostCardGateVaFn,
      0, 0, { 0 }, false, false },
#if defined(LSS_FINAL_STAND_RUNTIME)
    { "companion_completion", "frozen_local_companion", "loading_row_builder",
      kCompleteSiteVa, sizeof(kCompleteSiteBytes), kCompleteResumeVa, sizeof(kCompleteStubCode),
      kCompleteSiteBytes, CompleteSignatureOk, BuildCompleteStub, CompleteStubFieldsConsistent,
      CompleteGateVa, 0, 0, { 0 }, false, false },
    { "companion_online_progress", "frozen_local_companion", "loading_row_refresh",
      kProgressSiteVa, sizeof(kProgressSiteBytes), kProgressResumeVa, sizeof(kProgressStubCode),
      kProgressSiteBytes, ProgressSignatureOk, BuildProgressStub, ProgressStubFieldsConsistent,
      ProgressGateVa, 0, 0, { 0 }, false, false }
#endif
};

bool NameSiteBytesMatch()   { return BytesMatch(kNameSiteVa, kNameSiteBytes, kNameSiteSteal); }
bool NameResumeBytesMatch() { return BytesMatch(kNameResumeVa, kNameResumeBytes, 2u); }

// SITE 2's static half of G2. Every byte the site rests on, each failure naming its own sub-branch -
// including the two that make the tracked test POSSIBLE (the copy ctor's index store and the copy
// site), because `[ebp+0xA0]` being the slot index is a claim about THOSE bytes.
bool NameSignatureOk(char* why, unsigned whyCap) {
    if (!NameSiteBytesMatch())                                        { lstrcpynA(why, "name_site_bytes", whyCap); return false; }
    if (!NameResumeBytesMatch())                                      { lstrcpynA(why, "name_resume_bytes", whyCap); return false; }
    if (!BytesMatch(kNameDispatchVa, kNameDispatchBytes, 12))         { lstrcpynA(why, "name_dispatch", whyCap); return false; }
    if (!BytesMatch(kNameArgHeadVa, kNameArgHeadBytes, 4))            { lstrcpynA(why, "name_arg_head", whyCap); return false; }
    if (!BytesMatch(kNameArmAVa, kNameArmABytes, 14))                 { lstrcpynA(why, "name_arm_a", whyCap); return false; }
    if (!BytesMatch(kNameArmCVa, kNameArmCBytes, 6))                  { lstrcpynA(why, "name_arm_c", whyCap); return false; }
    if (!BytesMatch(kNameEpilogueVa, kNameEpilogueBytes, 4))          { lstrcpynA(why, "name_epilogue", whyCap); return false; }
    if (!BytesMatch(kNameRetVa, kNameRetBytes, 3))                    { lstrcpynA(why, "name_ret_a8", whyCap); return false; }
    if (!BytesMatch(kCopyCtorIndexVa, kCopyCtorIndexBytes, 12))       { lstrcpynA(why, "name_copy_index", whyCap); return false; }
    // ... and the ctor's FIRST store, which is what makes G8's read of `copy+0x00` a fact about
    // these bytes: the copy carries the LIVE slot's participant kind at its own `+0x00`.
    if (!BytesMatch(kCopyCtorTypeVa, kCopyCtorTypeBytes, 10))         { lstrcpynA(why, "name_copy_type", whyCap); return false; }
    if (!BytesMatch(kCopySiteVa, kCopySiteBytes, 18))                 { lstrcpynA(why, "name_copy_site", whyCap); return false; }
    if (!BytesMatch(kLocalizerRetVa, kLocalizerRetBytes, 3))          { lstrcpynA(why, "name_localizer_ret", whyCap); return false; }
    if (!BytesMatch(kRowNameCallVa, kRowNameCallBytes, 5))            { lstrcpynA(why, "name_call_site", whyCap); return false; }
    return true;
}

bool HostCardSignatureOk(char* why, unsigned whyCap) {
    if (!BytesMatch(kHostCardSiteVa, kHostCardSiteBytes, kHostCardSiteSteal)) {
        lstrcpynA(why, "host_card_site_bytes", whyCap); return false;
    }
    if (!BytesMatch(kHostCardResumeVa, kHostCardResumeBytes, sizeof(kHostCardResumeBytes))) {
        lstrcpynA(why, "host_card_resume", whyCap); return false;
    }
    if (!BytesMatch(kHostCardRangeCheckVa, kHostCardRangeCheckBytes,
                    sizeof(kHostCardRangeCheckBytes))) {
        lstrcpynA(why, "host_card_range_check", whyCap); return false;
    }
    return true;
}


// For each site, check the signature, probe site and stub-page patchability,
// and validate the emitted stub shape. Commit reads back the written bytes.
bool PlanExtraSites(char* why, unsigned whyCap) {
    for (unsigned s = 0; s < kExtraSiteCount; ++s) {
        LpExtraSite& site = g_extra[s];
        char sub[64];
        sub[0] = '\0';
        if (!site.signature(sub, sizeof(sub))) {
            char msg[96];
            wsprintfA(msg, "site_%s:%s", site.tag, sub);
            CountGuard(kGuardSiteSignature, msg);
            lstrcpynA(why, msg, whyCap);
            return false;
        }
        if (!SitePatchable(site.va, site.steal, sub, sizeof(sub))) {
            char msg[96];
            wsprintfA(msg, "site_%s:%s", site.tag, sub);
            CountGuard(kGuardRangeChecked, msg);
            lstrcpynA(why, msg, whyCap);
            return false;
        }
        if (!SitePatchable(site.page, site.stubLen, sub, sizeof(sub))) {
            char msg[96];
            wsprintfA(msg, "%s_stub_page_not_patchable:%s", site.tag, sub);
            CountGuard(kGuardRangeChecked, msg);
            lstrcpynA(why, msg, whyCap);
            return false;
        }
        unsigned char stub[kSiteStubMax];
        for (unsigned i = 0; i < site.stubLen; ++i) stub[i] = 0;
        if (site.build(stub, site.page, g_trackedMask) != site.stubLen ||
            !site.stubOk(stub, site.page, g_trackedMask)) {
            char msg[96];
            wsprintfA(msg, "%s_stub_fields", site.tag);
            CountGuard(kGuardSiteSignature, msg);
            lstrcpynA(why, msg, whyCap);
            return false;
        }
    }
    return true;
}

// THE COMMIT OF ONE FIVE-BYTE SITE - the same three writes site 1 performs, in the same order, with
// the same two content read-backs and the same rollback: the stub into this module's own page (read
// back), then the `jmp rel32` over the engine's window (read back). A failure at ANY step leaves the
// engine's own bytes in place, so the module never leaves a half-installed site.
bool CommitExtraSite(LpExtraSite& site) {
    char msg[96];
    unsigned char stub[kSiteStubMax];
    for (unsigned i = 0; i < site.stubLen; ++i) stub[i] = 0;
    site.build(stub, site.page, g_trackedMask);
    if (!WriteCode(site.mem, stub, site.stubLen)) {
        wsprintfA(msg, "%s_stub_write_failed", site.tag);
        CountGuard(kGuardRangeChecked, msg);
        return false;
    }
    if (!BytesMatch(site.page, stub, site.stubLen)) {
        wsprintfA(msg, "%s_stub_readback_mismatch", site.tag);
        CountGuard(kGuardNoPartialWrite, msg);
        return false;
    }
    unsigned char jump[kSiteStealMax];
    for (unsigned i = 0u; i < site.steal; ++i) jump[i] = 0x90; // any bytes beyond rel32 stay inert
    const unsigned rel = site.page - (site.va + 5u);
    jump[0] = 0xE9;
    jump[1] = (unsigned char)(rel & 0xFFu);
    jump[2] = (unsigned char)((rel >> 8) & 0xFFu);
    jump[3] = (unsigned char)((rel >> 16) & 0xFFu);
    jump[4] = (unsigned char)((rel >> 24) & 0xFFu);
    if (!WriteCode((void*)(ULONG_PTR)site.va, jump, site.steal)) {
        wsprintfA(msg, "%s_site_write_failed", site.tag);
        CountGuard(kGuardNoPartialWrite, msg);
        return false;
    }
    if (!BytesMatch(site.va, jump, site.steal)) {
        WriteCode((void*)(ULONG_PTR)site.va, site.window, site.steal);   // the engine's own bytes, back
        wsprintfA(msg, "%s_site_write_not_visible", site.tag);
        CountGuard(kGuardNoPartialWrite, msg);
        return false;
    }
    for (unsigned i = 0; i < site.steal; ++i) site.saved[i] = site.window[i];
    site.armed = true;
    site.savedValid = true;
    return true;
}

// ... and the RESTORE, which is also the ROLLBACK: `log` is 0 while a failed install puts the already
// patched sites back (the refusal is already named) and 1 at unload, where every site's own line -
// with its read-back - must appear. Either way the pages this module allocated are freed here.
void RestoreExtraSites(bool log) {
    for (unsigned s = 0; s < kExtraSiteCount; ++s) {
        LpExtraSite& site = g_extra[s];
        if (site.armed) {
            if (log) g_logEnabled = true;
            const bool wrote = WriteCode((void*)(ULONG_PTR)site.va, site.window, site.steal);
            const bool back = BytesMatch(site.va, site.window, site.steal);
            if (log) {
                char hex[64];
                hex[0] = '\0';
                HexLine(site.va, site.steal, hex, sizeof(hex));
                Log("LOADING_ROWS UNINSTALL site=0x%08X what=row_%s restored=%u verified=%u bytes=%s",
                    site.va, site.tag, (wrote ? 1u : 0u), (back ? 1u : 0u), hex);
            }
            site.armed = false;
            site.savedValid = false;
        }
        if (site.mem) {
            VirtualFree(site.mem, 0, MEM_RELEASE);
            site.mem = 0;
            site.page = 0;
        }
    }
}


unsigned char g_savedSiteBytes[kSiteSteal];
bool g_savedSiteBytesValid = false;
void* g_stubMem = 0;

bool SiteBytesMatch()   { return BytesMatch(kSiteVa, kSiteBytes, kSiteSteal); }
bool ResumeBytesMatch() { return BytesMatch(kResumeVa, kResumeBytes, 2u); }

bool WriteCode(void* dst, const void* src, unsigned len) {
    DWORD old = 0;
    if (!VirtualProtect(dst, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(dst, src, len);
    DWORD tmp = 0;
    VirtualProtect(dst, len, old, &tmp);
    FlushInstructionCache(GetCurrentProcess(), dst, len);
    return true;
}

// The site must cover committed, accessible, patchable pages; .text need not
// already be writable. Query each page and refuse uncommitted, guard, no-access
// or unqueryable regions. A VirtualProtect round trip tests patchability and
// immediately restores the original protection without writing the site bytes;
// failure to restore is reported as site_protect_restore_failed.
bool SitePatchable(unsigned va, unsigned len, char* why, unsigned whyCap) {
    if (!why || whyCap == 0u) return false;
    why[0] = '\0';
    if (!va || !len) { lstrcpynA(why, "site_no_address", whyCap); return false; }
    // 1. every page the window touches must be committed, accessible memory
    unsigned at = va;
    const unsigned end = va + len;
    while (at < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (VirtualQuery((const void*)(ULONG_PTR)at, &mbi, sizeof(mbi)) != sizeof(mbi)) {
            lstrcpynA(why, "site_unqueryable", whyCap); return false;
        }
        if (mbi.State != MEM_COMMIT) { lstrcpynA(why, "site_uncommitted", whyCap); return false; }
        if (mbi.Protect & PAGE_GUARD)    { lstrcpynA(why, "site_guard_page", whyCap); return false; }
        if (mbi.Protect & PAGE_NOACCESS) { lstrcpynA(why, "site_noaccess", whyCap); return false; }
        const unsigned regionEnd = (unsigned)(ULONG_PTR)mbi.BaseAddress + (unsigned)mbi.RegionSize;
        if (regionEnd <= at) { lstrcpynA(why, "site_unqueryable", whyCap); return false; }
        at = (regionEnd < end) ? regionEnd : end;
    }
    // 2. THE PROOF: the exact protection change the commit phase will need, and its immediate undo.
    DWORD old = 0;
    if (!VirtualProtect((void*)(ULONG_PTR)va, len, PAGE_EXECUTE_READWRITE, &old)) {
        lstrcpynA(why, "site_not_writable", whyCap); return false;
    }
    DWORD back = 0;
    if (!VirtualProtect((void*)(ULONG_PTR)va, len, old, &back)) {
        lstrcpynA(why, "site_protect_restore_failed", whyCap); return false;
    }
    return true;
}

// G2's static half: every byte and every instruction this module's analysis rests on. Each failure
// names its own sub-branch, so a moved instruction is diagnosable from the log alone.
bool SiteSignatureOk(char* why, unsigned whyCap) {
    if (!SiteBytesMatch())     { lstrcpynA(why, "site_bytes", whyCap); return false; }
    if (!ResumeBytesMatch())   { lstrcpynA(why, "resume_bytes", whyCap); return false; }
    for (unsigned i = 0; i < kSkipPartCount; ++i) {
        if (!BytesMatch(kSkipParts[i].va, kSkipParts[i].bytes, kSkipParts[i].len)) {
            lstrcpynA(why, "skip_chain", whyCap); return false;
        }
    }
    if (!BytesMatch(kGetSlotCallVa, kGetSlotCallBytes, 5))     { lstrcpynA(why, "getslot_call", whyCap); return false; }
    if (!BytesMatch(kEsiIsSlotVa, kEsiIsSlotBytes, 2))         { lstrcpynA(why, "esi_is_slot", whyCap); return false; }
    if (!BytesMatch(kAcceptEcxVa, kAcceptEcxBytes, 2))         { lstrcpynA(why, "accept_ecx", whyCap); return false; }
    if (!BytesMatch(kMapperCallVa, kMapperCallBytes, 5))       { lstrcpynA(why, "mapper_call", whyCap); return false; }
    if (!BytesMatch(kSlotIndexLoadVa, kSlotIndexLoadBytes, 6)) { lstrcpynA(why, "slot_index_load", whyCap); return false; }
    if (!BytesMatch(kRowSlotStoreVa, kRowSlotStoreBytes, 3))   { lstrcpynA(why, "row_slot_store", whyCap); return false; }
    if (!BytesMatch(kRowShowVa, kRowShowBytes, 5))             { lstrcpynA(why, "row_show_call", whyCap); return false; }
    if (!BytesMatch(kRowNameCallVa, kRowNameCallBytes, 5))     { lstrcpynA(why, "row_name_call", whyCap); return false; }
    if (!BytesMatch(kRowNameType0Va, kRowNameType0Bytes, 6))   { lstrcpynA(why, "row_name_type0_arm", whyCap); return false; }
    if (!BytesMatch(kRowDetailsVa, kRowDetailsBytes, 5))       { lstrcpynA(why, "row_details_call", whyCap); return false; }
    if (!BytesMatch(kRowArtVa, kRowArtBytes, 5))               { lstrcpynA(why, "row_art_call", whyCap); return false; }
    if (!BytesMatch(kLoopTailVa, kLoopTailBytes, 3))           { lstrcpynA(why, "loop_tail", whyCap); return false; }
    if (!BytesMatch(kLoopCountCmpVa, kLoopCountCmpBytes, 6))   { lstrcpynA(why, "loop_count_cmp", whyCap); return false; }
    return true;
}

// G3: the configured mask is a usable slot set.
bool SlotMaskOk(char* why, unsigned whyCap) {
    if (g_trackedMask == 0u) { lstrcpynA(why, "mask_is_zero", whyCap); return false; }
    if (g_trackedMask >> 8u) { lstrcpynA(why, "bit_above_slot_7", whyCap); return false; }
    unsigned bits = 0u;
    for (unsigned s = 0; s <= kSlotIndexMax; ++s) if (g_trackedMask & (1u << s)) ++bits;
    if (bits == 0u)          { lstrcpynA(why, "no_slot_bits", whyCap); return false; }
    if (bits > kSlotsMax)    { lstrcpynA(why, "too_many_slot_bits", whyCap); return false; }
    return true;
}

// G4: the engine's own GameInfo, and the storage for every slot the mask names. `why` is EMPTIED on
// success and carries the sub-branch on failure.
bool FormGameInfoOk(unsigned giHint, char* why, unsigned whyCap) {
    why[0] = '\0';
    unsigned gi = 0;
    if (giHint) {
        gi = giHint;
    } else {
        unsigned chain = 0;
        if (!ReadDword(kGiGlobalChain, &chain) || chain < 0x00010000u) {
            lstrcpynA(why, "engine_chain_unreadable", whyCap); return false;
        }
        if (!ReadDword(chain + kGiGlobalOffset, &gi) || gi < 0x00010000u) {
            lstrcpynA(why, "engine_gameinfo_unreadable", whyCap); return false;
        }
    }
    unsigned count = 0;
    if (!ReadDword(gi + kGiSlotCount, &count)) { lstrcpynA(why, "slot_count_unreadable", whyCap); return false; }
    if (count == 0u || count > kSlotCountMax)  { lstrcpynA(why, "slot_count_out_of_range", whyCap); return false; }
    unsigned array = 0;
    if (!ReadDword(gi + kGiSlotArray, &array) || array < 0x00010000u) {
        lstrcpynA(why, "slot_array_unreadable", whyCap); return false;
    }
    for (unsigned s = 0; s <= kSlotIndexMax; ++s) {
        if (!(g_trackedMask & (1u << s))) continue;
        unsigned ignore = 0;
        if (!ReadDword(array + s * kSlotStride + kSlotIndex, &ignore)) {
            lstrcpynA(why, "slot_index_field_uncommitted", whyCap); return false;
        }
        if (!ReadDword(array + s * kSlotStride + kSlotType, &ignore)) {
            lstrcpynA(why, "slot_type_field_uncommitted", whyCap); return false;
        }
    }
#if !defined(LSS_FINAL_STAND_RUNTIME)
    g_giVa = gi;
#endif
    return true;
}

// G5: the reconciliation report (never a refusal). It carries the runtime guard's outcome too, so one
// line answers "what did this module actually do?" - including the case where it was armed and
// deliberately substituted nothing.
void LogObserved() {
    char want[64], got[64], missing[64];
    SlotsListText(g_trackedMask, want, sizeof(want));
    SlotsListText(g_observedMask, got, sizeof(got));
    const unsigned missingMask = g_trackedMask & ~g_observedMask;
    SlotsListText(missingMask, missing, sizeof(missing));
    // Name and kind counters report substitutions and guarded refusals by reason.
    Log("LOADING_ROWS OBSERVED hits=%u substitutions=%u skipped=%u skip_why=%s configured=[%s] "
        "substituted=[%s] not_seen=[%s] name_hits=%u name_ours=%u name_vanilla=%u name_withheld=%u "
        "name_why=%s kind_refused=%u kind_why=%s name_kind_refused=%u name_kind_why=%s",
        g_hits, g_substitutions, g_skips, (g_skips ? g_skipWhy : "-"), want, got,
        (missingMask ? missing : "-"),
        g_nameHits, g_nameOurs, g_nameVanilla, g_nameWithheld, (g_nameWithheld ? g_nameSkipWhy : "-"),
        g_kindRefusals, (g_kindRefusals ? g_kindWhy : "-"),
        g_nameKindRefusals, (g_nameKindRefusals ? g_nameKindWhy : "-"));
}

// The plan validates static guards and stub bytes without requiring a session.
// LpHitGate validates GameInfo at hit time.
bool PlanAndVerify(char* why, unsigned whyCap) {
    why[0] = '\0';
    char sub[64];
    sub[0] = '\0';
    if (!PeIdentityOk(true, sub, sizeof(sub))) {
        char msg[96];
        wsprintfA(msg, "identity:%s", sub);
        CountGuard(kGuardImageSha256, msg);
        lstrcpynA(why, sub, whyCap);
        return false;
    }
    if (!SiteSignatureOk(sub, sizeof(sub))) { CountGuard(kGuardSiteSignature, sub); lstrcpynA(why, sub, whyCap); return false; }
    if (!SlotMaskOk(sub, sizeof(sub)))      { CountGuard(kGuardSlotMask, sub);      lstrcpynA(why, sub, whyCap); return false; }
    // GameInfo is validated from the hook frame at hit time; install-time site
    // patchability is checked by a VirtualProtect round trip.
    if (!SitePatchable(kSiteVa, kSiteSteal, sub, sizeof(sub))) {
        CountGuard(kGuardRangeChecked, sub); lstrcpynA(why, sub, whyCap); return false;
    }

    // THE STUB, built for the page it will live in - and re-derived from its own bytes.
    unsigned char stub[kStubLen];
    BuildStub(stub, g_stubPage, g_trackedMask);
    if (!StubFieldsConsistent(stub, g_stubPage, g_trackedMask)) {
        CountGuard(kGuardSiteSignature, "stub_fields");
        lstrcpynA(why, "stub_fields", whyCap);
        return false;
    }
    if (StubGateTarget(stub, g_stubPage) != (unsigned)(ULONG_PTR)&LpHitGate) {
        CountGuard(kGuardSiteSignature, "stub_gate_target");
        lstrcpynA(why, "stub_gate_target", whyCap);
        return false;
    }
    if (StubJumpTarget(stub, g_stubPage) != kResumeVa) {
        CountGuard(kGuardSiteSignature, "stub_jump_target");
        lstrcpynA(why, "stub_jump_target", whyCap);
        return false;
    }
    // The plan checks that the stub page is committed and patchable.
    // Stub content is written and read back only during commit.
    {
        char pgWhy[64];
        pgWhy[0] = '\0';
        if (!SitePatchable(g_stubPage, kStubLen, pgWhy, sizeof(pgWhy))) {
            // THE STUB PAGE'S OWN VOCABULARY: an uncommitted page is the shape this arm has always
            // named; any other shape says which one it was (`stub_page_not_patchable:<shape>`).
            char msg[96];
            msg[0] = '\0';
            if (lstrcmpA(pgWhy, "site_uncommitted") == 0) lstrcpynA(msg, "stub_page_uncommitted", sizeof(msg));
            else wsprintfA(msg, "stub_page_not_patchable:%s", pgWhy);
            CountGuard(kGuardRangeChecked, msg);
            lstrcpynA(why, msg, whyCap);
            return false;
        }
    }
    return true;
}

bool Install() {
    g_disabled = false;
    g_lastRefused = false;
    LogInit();
    // own_dir_steam distinguishes an accepted module-directory Steam path from
    // a path outside Steam. Refused paths remain empty and are not logged.
    Log("LOADING_ROWS LOG_BOUNDARY own_dir_steam=%u path=\"%s\" (a path carrying \\steamapps\\ or "
        "\\steam\\ is refused UNLESS it is inside this module's own directory; every other Steam path is refused before any write)",
        g_logOwnDirSteam, g_logPath[0] ? g_logPath : "(none)");
    // The self-test host sets this: Install() must never consider patching a process that is not
    // running the analysed image, even when the carrier says `enable=1`.
    if (GetEnvironmentVariableA("LSS_LOADING_ROWS_SELFTEST", 0, 0) != 0) {
        CountGuard(kGuardImageSha256, "selftest_process");
        Log("LOADING_ROWS DISABLED reason=selftest_process");
        g_disabled = true;
        return false;
    }

    LoadConfig();
    LogConfig();

    if (g_enable != 1u) {
        g_disabled = true;
        Log("LOADING_ROWS DISABLED enable=%u src=%s (nothing read, patched or allocated)",
            g_enable, g_enableSrc);
        return true;
    }

    // --- THE PLAN ---------------------------------------------------------
    {
        char pe[64];
        pe[0] = '\0';
        if (!ProcessIsAnalysedImage() || !PeIdentityOk(false, pe, sizeof(pe))) {
            char msg[96];
            wsprintfA(msg, "not_the_analysed_image:%s", (pe[0] ? pe : "base"));
            CountGuard(kGuardImageSha256, msg);
            Log("LOADING_ROWS DISABLED reason=not_the_analysed_image base=0x%08X why=%s",
                ModuleBase(), (pe[0] ? pe : "base"));
            g_disabled = true;
            return false;
        }
    }

    // The page the stub will live in. Allocated ONLY here (after the carrier said `enable=1`), and
    // freed again by every refusal path below.
    g_stubMem = VirtualAlloc(0, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!g_stubMem) {
        CountGuard(kGuardRangeChecked, "stub_page_alloc_failed");
        return false;
    }
    g_stubPage = (unsigned)(ULONG_PTR)g_stubMem;
    // The hook supplies GameInfo at hit time, where the gate validates it. An
    // install-time global read could be absent or stale by the time a row is built.
    g_formVa = 0;
    g_giVa = 0;
    g_slotVa = 0;

    char why[96];
    if (!PlanAndVerify(why, sizeof(why))) {
        VirtualFree(g_stubMem, 0, MEM_RELEASE);
        g_stubMem = 0;
        g_stubPage = 0;
        return false;
    }
    // SITE 2's own page, then the WHOLE plan of every table site before the first byte of ANY site is
    // written (plan-then-commit, unchanged). One loop, one site at a time - a further site is a row.
    for (unsigned s = 0; s < kExtraSiteCount; ++s) {
        g_extra[s].mem = VirtualAlloc(0, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!g_extra[s].mem) {
            CountGuard(kGuardRangeChecked, "new_site_page_alloc_failed");
            RestoreExtraSites(false);
            VirtualFree(g_stubMem, 0, MEM_RELEASE);
            g_stubMem = 0;
            g_stubPage = 0;
            return false;
        }
        g_extra[s].page = (unsigned)(ULONG_PTR)g_extra[s].mem;
    }
    if (!PlanExtraSites(why, sizeof(why))) {
        RestoreExtraSites(false);
        VirtualFree(g_stubMem, 0, MEM_RELEASE);
        g_stubMem = 0;
        g_stubPage = 0;
        return false;
    }

    // --- THE COMMIT -------------------------------------------------------
    // Nothing above this line writes a byte of the engine's memory.
    unsigned char stub[kStubLen];
    BuildStub(stub, g_stubPage, g_trackedMask);
    if (!WriteCode(g_stubMem, stub, kStubLen)) {
        CountGuard(kGuardRangeChecked, "stub_write_failed");
        VirtualFree(g_stubMem, 0, MEM_RELEASE);
        g_stubMem = 0;
        return false;
    }
    // Read back the written stub before patching the engine site; on mismatch,
    // refuse and free the page.
    if (!BytesMatch(g_stubPage, stub, kStubLen)) {
        CountGuard(kGuardNoPartialWrite, "stub_readback_mismatch");
        VirtualFree(g_stubMem, 0, MEM_RELEASE);
        g_stubMem = 0;
        g_stubPage = 0;
        return false;
    }
    unsigned char jump[kSiteSteal];
    const unsigned rel = g_stubPage - (kSiteVa + 5u);
    jump[0] = 0xE9;
    jump[1] = (unsigned char)(rel & 0xFFu);
    jump[2] = (unsigned char)((rel >> 8) & 0xFFu);
    jump[3] = (unsigned char)((rel >> 16) & 0xFFu);
    jump[4] = (unsigned char)((rel >> 24) & 0xFFu);

    unsigned char restore[kSiteSteal];
    for (unsigned i = 0; i < kSiteSteal; ++i) restore[i] = kSiteBytes[i];

    if (!WriteCode((void*)(ULONG_PTR)kSiteVa, jump, kSiteSteal)) {
        CountGuard(kGuardNoPartialWrite, "site_write_failed");
#if defined(LSS_UNIFIED_RUNTIME)
        g_savedSiteBytesValid = true; // retain possibly reachable pages for process lifetime
#else
        VirtualFree(g_stubMem, 0, MEM_RELEASE);
        g_stubMem = 0;
#endif
        return false;
    }
    if (!BytesMatch(kSiteVa, jump, kSiteSteal)) {
        // The patch did not take: put the engine's bytes back and refuse.
        WriteCode((void*)(ULONG_PTR)kSiteVa, restore, kSiteSteal);
        CountGuard(kGuardNoPartialWrite, "site_write_not_visible");
#if defined(LSS_UNIFIED_RUNTIME)
        g_savedSiteBytesValid = true;
#else
        VirtualFree(g_stubMem, 0, MEM_RELEASE);
        g_stubMem = 0;
#endif
        return false;
    }
    for (unsigned i = 0; i < kSiteSteal; ++i) g_savedSiteBytes[i] = restore[i];
    g_savedSiteBytesValid = true;

    // --- SITE 2, the same three writes, and the same rollback: a failure here puts site 1 back by
    // name first, so a refused install has written NOTHING anywhere.
    for (unsigned s = 0; s < kExtraSiteCount; ++s) {
        if (!CommitExtraSite(g_extra[s])) {
#if !defined(LSS_UNIFIED_RUNTIME)
            RestoreExtraSites(false);
            WriteCode((void*)(ULONG_PTR)kSiteVa, kSiteBytes, kSiteSteal);
            g_savedSiteBytesValid = false;
            VirtualFree(g_stubMem, 0, MEM_RELEASE);
            g_stubMem = 0;
            g_stubPage = 0;
#endif
            // Unified runtime retains all possibly live pages and reports a
            // failed stop; it never frees a trampoline still in flight.
            return false;
        }
    }

    g_installed = true;
#if defined(LSS_UNIFIED_RUNTIME)
    g_subLineBuilt = RuntimeLogsEnabled();
    g_nameLineBuilt = g_subLineBuilt;
#else
    g_subLineBuilt = true;   // the hook is in place: the reconciliation report and the lazy renderer arm
    g_nameLineBuilt = true;
#endif
    // `gameinfo=` says `none_at_install` ON PURPOSE: the module is armed without one, and the value it
    // substitutes with is validated per hit. That is the whole correction, and it is visible here.
    Log("LOADING_ROWS INSTALLED site=0x%08X steal=%u resume=0x%08X stub=0x%08X stub_len=%u "
        "mask=0x%08X form_field=0x%X slot_index_field=0x%X gameinfo=none_at_install "
        "runtime_guard=form_gameinfo hint=hook_frame+0xc",
        kSiteVa, kSiteSteal, kResumeVa, g_stubPage, kStubLen, g_trackedMask,
        kFormGameInfoField, kSlotIndex);
#if defined(LSS_UNIFIED_RUNTIME)
    if (RuntimeLogsEnabled())
#endif
    {
        char hex[160];
        hex[0] = '\0';
        HexLine(g_stubPage, kStubLen, hex, sizeof(hex));
        Log("LOADING_ROWS STUB bytes=%s", hex);
    }
#if defined(LSS_UNIFIED_RUNTIME)
    if (RuntimeLogsEnabled())
#endif
    {
        for (unsigned s = 0; s < kExtraSiteCount; ++s) {
            const LpExtraSite& site = g_extra[s];
            Log("LOADING_ROWS INSTALLED site=0x%08X what=row_%s steal=%u resume=0x%08X stub=0x%08X "
                "stub_len=%u mask=0x%08X runtime_guard=%s hint=%s",
                site.va, site.tag, site.steal, site.resumeVa, site.page, site.stubLen, g_trackedMask,
                site.runtimeGuard, site.hint);
            char hex[200];
            hex[0] = '\0';
            HexLine(site.page, site.stubLen, hex, sizeof(hex));
            Log("LOADING_ROWS STUB site=0x%08X bytes=%s", site.va, hex);
        }
    }
    return true;
}

void Uninstall() {
    g_logEnabled = true;   // the restore itself must be logged even if a test muted the log
    if (g_installed || g_savedSiteBytesValid) {
        // RESTORE, exactly the five displaced bytes, and PROVE it by reading them back.
        const bool wrote = WriteCode((void*)(ULONG_PTR)kSiteVa, kSiteBytes, kSiteSteal);
        const bool back = BytesMatch(kSiteVa, kSiteBytes, kSiteSteal);
        char hex[64];
        hex[0] = '\0';
        HexLine(kSiteVa, kSiteSteal, hex, sizeof(hex));
        Log("LOADING_ROWS UNINSTALL site=0x%08X restored=%u verified=%u bytes=%s",
            kSiteVa, (wrote ? 1u : 0u), (back ? 1u : 0u), hex);
        g_installed = false;
        g_savedSiteBytesValid = false;
    }
    // SITE 2 restores itself, by name, and proves its own restore by reading it back.
    RestoreExtraSites(true);
    if (g_subLineBuilt) LogObserved();
    if (g_stubMem) {
        VirtualFree(g_stubMem, 0, MEM_RELEASE);
        g_stubMem = 0;
        g_stubPage = 0;
    }
    g_subLineBuilt = false;
    g_nameLineBuilt = false;
    g_subLinesGeneration = 0u;
    g_nameLinesGeneration = 0u;
    for (unsigned i = 0; i < kSubLinesMax; ++i) g_subLinesReady[i] = false;
    for (unsigned i = 0; i < kNameLinesMax; ++i) g_nameLinesReady[i] = false;
}

} // namespace lp

#if !defined(LSS_FINAL_STAND_RUNTIME)
// ===========================================================================
// 11. the exports: the loader's entry points, and the self-test host's
// ===========================================================================
extern "C" __declspec(dllexport) int LpInstall() { return lp::Install() ? 1 : 0; }
extern "C" __declspec(dllexport) void LpUninstall() { lp::Uninstall(); }
extern "C" __declspec(dllexport) int LpInstalled() { return lp::g_installed ? 1 : 0; }
extern "C" __declspec(dllexport) int LpDisabled() { return lp::g_disabled ? 1 : 0; }
extern "C" __declspec(dllexport) unsigned LpRefusals() { return lp::g_refusals; }
extern "C" __declspec(dllexport) unsigned LpHits() { return lp::g_hits; }
extern "C" __declspec(dllexport) unsigned LpSubstitutions() { return lp::g_substitutions; }
// THE RUNTIME SKIP COUNTER, and the reason: a withheld substitution is NOT an install refusal, so it
// is counted here and named in `LpSkipWhy()` rather than inflating `LpRefusals()`.
extern "C" __declspec(dllexport) unsigned LpSkips() { return lp::g_skips; }
extern "C" __declspec(dllexport) const char* LpSkipWhy() { return lp::g_skipWhy; }
// Expose per-site participant-kind refusal counts and reasons to the self-test.
extern "C" __declspec(dllexport) unsigned LpKindRefusals() { return lp::g_kindRefusals; }
extern "C" __declspec(dllexport) const char* LpKindWhy() { return lp::g_kindWhy; }
extern "C" __declspec(dllexport) unsigned LpNameKindRefusals() { return lp::g_nameKindRefusals; }
extern "C" __declspec(dllexport) const char* LpNameKindWhy() { return lp::g_nameKindWhy; }
extern "C" __declspec(dllexport) unsigned LpKindLocalMax() { return lp::kKindLocalParticipantMax; }
// The kind TEST itself, so the self-test drives the module's real predicate over the whole accepted
// type space rather than a re-implementation of it.
extern "C" __declspec(dllexport) unsigned LpParticipantIsLocalKind(unsigned kind) {
    return lp::ParticipantIsLocalKind(kind) ? 1u : 0u;
}
// The gate, for the self-test host (which cannot take the address of a function it does not import)
// and for the static verifier, which checks that the emitted stub's `call rel32` lands on it.
extern "C" __declspec(dllexport) unsigned LpGateVa() { return (unsigned)(ULONG_PTR)&lp::LpHitGate; }
extern "C" __declspec(dllexport) unsigned LpHitGateForTest(unsigned slotVa, unsigned formVa, unsigned giVa) {
    return lp::LpHitGate(slotVa, formVa, giVa);
}
extern "C" __declspec(dllexport) unsigned LpObservedMask() { return lp::g_observedMask; }
extern "C" __declspec(dllexport) unsigned LpTrackedMask() { return lp::g_trackedMask; }
extern "C" __declspec(dllexport) unsigned LpEnable() { return lp::g_enable; }
extern "C" __declspec(dllexport) const char* LpEnableSource() { return lp::g_enableSrc; }
extern "C" __declspec(dllexport) const char* LpSlotsSource() { return lp::g_slotsSrc; }
extern "C" __declspec(dllexport) const char* LpLastGuard() { return lp::g_lastGuard; }
extern "C" __declspec(dllexport) const char* LpLastWhy() { return lp::g_lastWhy; }
extern "C" __declspec(dllexport) const char* LpGuardName(unsigned guard) { return lp::GuardName((int)guard); }
extern "C" __declspec(dllexport) unsigned LpSiteVa() { return lp::kSiteVa; }
extern "C" __declspec(dllexport) unsigned LpSiteSteal() { return lp::kSiteSteal; }
extern "C" __declspec(dllexport) unsigned LpResumeVa() { return lp::kResumeVa; }
extern "C" __declspec(dllexport) unsigned LpStubLength() { return lp::kStubLen; }
extern "C" __declspec(dllexport) unsigned LpStubEntryVa() { return lp::kStubEntryVa; }
extern "C" __declspec(dllexport) unsigned LpBuildStub(unsigned char* out, unsigned stubVa, unsigned mask) {
    return lp::BuildStub(out, stubVa, mask);
}
extern "C" __declspec(dllexport) int LpRowIndexForSlot(unsigned giVa, unsigned slotIndex) {
    return (int)lp::RowIndexForSlot(giVa, slotIndex);
}
// Expose the name site pins, gate and stub to the self-test host.
extern "C" __declspec(dllexport) unsigned LpNameSiteVa() { return lp::kNameSiteVa; }
extern "C" __declspec(dllexport) unsigned LpNameResumeVa() { return lp::kNameResumeVa; }
extern "C" __declspec(dllexport) unsigned LpNameStubLength() { return lp::kNameStubLen; }
extern "C" __declspec(dllexport) unsigned LpNameGateVa() { return (unsigned)(ULONG_PTR)&lp::LpNameGate; }
extern "C" __declspec(dllexport) unsigned LpBuildNameStub(unsigned char* out, unsigned stubVa, unsigned mask) {
    return lp::BuildNameStub(out, stubVa, mask);
}
extern "C" __declspec(dllexport) unsigned LpNameGateForTest(unsigned frameVa) {
    return lp::LpNameGate(frameVa);
}
// The counters and the rendered line, so the host can require them and a live log can be read back.
extern "C" __declspec(dllexport) unsigned LpNameOurs() { return lp::g_nameOurs; }
extern "C" __declspec(dllexport) unsigned LpNameVanilla() { return lp::g_nameVanilla; }
extern "C" __declspec(dllexport) unsigned LpNameWithheld() { return lp::g_nameWithheld; }
extern "C" __declspec(dllexport) const char* LpNameSkipWhy() { return lp::g_nameSkipWhy; }
extern "C" __declspec(dllexport) const char* LpNameLine(unsigned slot) {
    return (slot < lp::kNameLinesMax && lp::g_nameLinesReady[slot]) ? lp::g_nameLines[slot] : "";
}
extern "C" __declspec(dllexport) const char* LpNameArmedLine() {
    return lp::g_extra[0].armed ? "armed" : "not_armed";
}
extern "C" __declspec(dllexport) int LpSelfTest(char* detail, unsigned cap);
extern "C" __declspec(dllexport) int LpSlotListSelfTest(unsigned* detail, char* text, unsigned cap);
extern "C" __declspec(dllexport) int LpStubExecSelfTest(unsigned* detail);
extern "C" __declspec(dllexport) int LpConfigSwitchSelfTest(unsigned* detail, char* text, unsigned cap);


// ===========================================================================
// 12. THE SELF-TESTS (no game, no patch of any game code)
// ===========================================================================
namespace lp {

// The only config writer in this source. It is NOT called on any production path: the carrier is
// never written by the module, and this exists so the reader can be driven on real files (the
// self-test writes a SIBLING of the production carrier and removes it again).
bool WriteConfigAt(const char* path, const char* text) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD wrote = 0;
    const unsigned len = (unsigned)lstrlenA(text);
    const BOOL ok = WriteFile(h, text, len, &wrote, 0);
    CloseHandle(h);
    return ok && wrote == len;
}

void SetDetail(char* detail, unsigned cap, const char* msg) {
    if (!detail || cap == 0u) return;
    lstrcpynA(detail, msg, cap);
}

// ---- the self-tests' EVIDENCE, as printed text -------------------------------
//
// Collect the gate verdicts, counters, memory preservation and named refusals
// as bounded self-test evidence.
//
// Evidence output is bounded; truncation is explicitly marked by Ev().
char g_execEvidence[8192] = "";
unsigned g_execEvidenceLen = 0u;
bool g_evOverflowed = false;   // set once when a line was dropped (see `Ev`)
// The case loop's own trace (see `StubExecSelfTest`): a channel the evidence buffer's bound cannot
// truncate, exported as `LpExecDebug` and printed by the self-test host when that check fails.
char g_kindTrace[256] = "";

void EvReset() {
    g_execEvidence[0] = '\0';
    g_execEvidenceLen = 0u;
    g_evOverflowed = false;
}

void Ev(const char* fmt, ...) {
    // A DROPPED LINE IS NOT A FACT THAT WAS NEVER MEASURED, so the buffer SAYS SO when it fills -
    // measured while the G8 self-test was written: a late failing assertion's own `Ev` lines were
    // dropped by this bound, and the absence looked exactly like "that case never ran". The marker is
    // bounded and written once.
    if (g_execEvidenceLen + 2u >= sizeof(g_execEvidence)) {
        if (!g_evOverflowed) {
            g_evOverflowed = true;
            static const char kOver[] = "\n[evidence truncated: the evidence buffer is full]\n";
            const unsigned room = (unsigned)sizeof(g_execEvidence) - 1u - g_execEvidenceLen;
            unsigned i = 0;
            for (; i < room && kOver[i]; ++i) g_execEvidence[g_execEvidenceLen + i] = kOver[i];
            g_execEvidence[g_execEvidenceLen + i] = '\0';
            g_execEvidenceLen += i;
        }
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    const unsigned left = (unsigned)sizeof(g_execEvidence) - g_execEvidenceLen;
    _vsnprintf(g_execEvidence + g_execEvidenceLen, left - 1u, fmt, ap);
    va_end(ap);
    g_execEvidence[sizeof(g_execEvidence) - 1u] = '\0';
    g_execEvidenceLen = (unsigned)lstrlenA(g_execEvidence);
    if (g_execEvidenceLen + 1u < sizeof(g_execEvidence)) {
        g_execEvidence[g_execEvidenceLen] = '\n';
        g_execEvidence[g_execEvidenceLen + 1u] = '\0';
        ++g_execEvidenceLen;
    }
}

bool ArenaSame(const unsigned char* a, const unsigned char* b, unsigned n) {
    for (unsigned i = 0; i < n; ++i) if (a[i] != b[i]) return false;
    return true;
}

// ---- the pinned constants, the guards, the stub skeleton ---------------------
int SelfTest(char* detail, unsigned cap) {
    SetDetail(detail, cap, "");
    EvReset();   // one evidence run per self-test host call, starting here
    if (LssProductSessionGateSelfTestV1() != 0u || !ProductSessionGateSelfTest()) {
        SetDetail(detail, cap, "product_session_gate"); return 100;
    }
    // 1. the site
    if (kSiteVa != 0x004A18DBu)                                     { SetDetail(detail, cap, "site_va"); return 1; }
    if (kSiteSteal != 5u)                                           { SetDetail(detail, cap, "site_steal"); return 2; }
    if (kSiteBytes[0] != 0x8B || kSiteBytes[1] != 0x06 ||
        kSiteBytes[2] != 0x83 || kSiteBytes[3] != 0xF8 ||
        kSiteBytes[4] != 0x07)                                      { SetDetail(detail, cap, "site_bytes"); return 3; }
    if (kResumeVa != kSiteVa + kSiteSteal)                          { SetDetail(detail, cap, "resume_not_boundary"); return 4; }
    if (kResumeVa != 0x004A18E0u)                                   { SetDetail(detail, cap, "resume_va"); return 5; }
    if (kBuilderVa != 0x004A183Eu)                                  { SetDetail(detail, cap, "builder_va"); return 6; }
    // 2. the image identity the guards compare against
    if (kImageBase != 0x00400000u || kTimeDateStamp != 0x57080767u) { SetDetail(detail, cap, "pe_identity"); return 7; }
    if (kSizeOfImage != 0x01375000u || kMachineI386 != 0x014Cu)     { SetDetail(detail, cap, "pe_identity2"); return 8; }
    if (lstrlenA(kExeSha256) != (int)kSha256HexLen)                 { SetDetail(detail, cap, "sha_len"); return 9; }
    // 3. the GameInfo layout - the slot INDEX field is the one the whole design hangs on
    if (kSlotIndex != 0x98u || kSlotType != 0x00u)                  { SetDetail(detail, cap, "slot_fields"); return 10; }
    if (kSlotStride != 0xA8u || kGiSlotArray != 0x810u)             { SetDetail(detail, cap, "gi_layout"); return 11; }
    if (kGiSlotCount != 0x814u || kFormGameInfoField != 0x174u)     { SetDetail(detail, cap, "gi_layout2"); return 12; }
    if (kGiGlobalChain != 0x01335A78u || kGiGlobalOffset != 0x118u) { SetDetail(detail, cap, "gi_chain"); return 13; }
    if (kSlotIndexMax != 7u || kSlotCountMax != 8u)                 { SetDetail(detail, cap, "slot_bounds"); return 14; }
    // 4. the stub's own geometry
    if (kStubLen != 40u)                                            { SetDetail(detail, cap, "stub_len"); return 15; }
    if (kStubCallVa != 14u || kStubCallOff != 15u)                  { SetDetail(detail, cap, "stub_call_off"); return 16; }
    if (kStubJumpVa != 35u || kStubJumpOff != 36u)                  { SetDetail(detail, cap, "stub_jump_off"); return 17; }
    if (kStubEntryVa != kSiteVa)                                    { SetDetail(detail, cap, "stub_entry"); return 18; }
    // 5. the carrier
    if (lstrcmpA(kConfigRelPath, "lss\\loading_rows_config.ini") != 0) { SetDetail(detail, cap, "config_rel_path"); return 19; }
    if (lstrcmpA(kConfigSection, "loading_rows") != 0)              { SetDetail(detail, cap, "config_section"); return 20; }
    if (lstrcmpA(kConfigKey, "enable") != 0)                        { SetDetail(detail, cap, "config_key"); return 21; }
    if (lstrcmpA(kConfigKeySlots, "slots") != 0)                    { SetDetail(detail, cap, "config_key_slots"); return 22; }
    if (kEnableDefault != 0u)                                       { SetDetail(detail, cap, "enable_default_not_off"); return 23; }
    if (kConfigReadMax != 4095u)                                    { SetDetail(detail, cap, "config_read_max"); return 24; }
    if (kTrackedMaskDefault != 0x06u)                               { SetDetail(detail, cap, "default_mask"); return 25; }
    if (lstrcmpA(kSlotsDefaultText, "1,2") != 0)                    { SetDetail(detail, cap, "default_slots_text"); return 26; }
    // 6. the guard names the log prints
    if (lstrcmpA(GuardName(kGuardImageSha256), "image_sha256") != 0)        { SetDetail(detail, cap, "guard_name_1"); return 27; }
    if (lstrcmpA(GuardName(kGuardSiteSignature), "site_signature") != 0)    { SetDetail(detail, cap, "guard_name_2"); return 28; }
    if (lstrcmpA(GuardName(kGuardSlotMask), "slot_mask") != 0)              { SetDetail(detail, cap, "guard_name_3"); return 29; }
    if (lstrcmpA(GuardName(kGuardFormGameInfo), "form_gameinfo") != 0)      { SetDetail(detail, cap, "guard_name_4"); return 30; }
    if (lstrcmpA(GuardName(kGuardObserved), "observed") != 0)               { SetDetail(detail, cap, "guard_name_5"); return 31; }
    if (lstrcmpA(GuardName(kGuardRangeChecked), "range_checked") != 0)      { SetDetail(detail, cap, "guard_name_6"); return 32; }
    if (lstrcmpA(GuardName(kGuardNoPartialWrite), "no_partial_write") != 0) { SetDetail(detail, cap, "guard_name_7"); return 33; }
    if (lstrcmpA(GuardName(kLpOk), "ok") != 0)                              { SetDetail(detail, cap, "guard_name_0"); return 34; }

    // 7. THE EMITTED STUB, byte for byte, at its own site address
    unsigned char stub[kStubLen];
    for (unsigned i = 0; i < kStubLen; ++i) stub[i] = 0;
    if (BuildStub(stub, kStubEntryVa, kTrackedMaskDefault) != kStubLen)     { SetDetail(detail, cap, "stub_build"); return 40; }
    for (unsigned i = 0; i < kSiteSteal; ++i) if (stub[i] != kSiteBytes[i]) { SetDetail(detail, cap, "stub_displaced"); return 41; }
    if (stub[5] != 0x9C || stub[6] != 0x52 || stub[7] != 0x51)              { SetDetail(detail, cap, "stub_save"); return 42; }
    if (stub[8] != 0x8B || stub[9] != 0x55 || stub[10] != 0x0C)             { SetDetail(detail, cap, "stub_gi_arg"); return 43; }
    if (stub[11] != 0x52 || stub[12] != 0x53 || stub[13] != 0x56)           { SetDetail(detail, cap, "stub_call_args"); return 44; }
    if (stub[14] != 0xE8)                                                   { SetDetail(detail, cap, "stub_call_opcode"); return 45; }
    if (StubGateTarget(stub, kStubEntryVa) != (unsigned)(ULONG_PTR)&LpHitGate) {
        SetDetail(detail, cap, "stub_call_target"); return 46;
    }
    if (stub[19] != 0x83 || stub[20] != 0xC4 || stub[21] != 0x0C)           { SetDetail(detail, cap, "stub_cdecl_drop"); return 47; }
    if (stub[22] != 0x85 || stub[23] != 0xC0)                               { SetDetail(detail, cap, "stub_test_verdict"); return 48; }
    if (stub[24] != 0x74 || stub[25] != 0x04)                               { SetDetail(detail, cap, "stub_je"); return 49; }
    if (stub[26] != 0x33 || stub[27] != 0xC0)                               { SetDetail(detail, cap, "stub_xor"); return 50; }
    if (stub[28] != 0xEB || stub[29] != 0x02)                               { SetDetail(detail, cap, "stub_skip_jmp"); return 51; }
    if (stub[30] != 0x8B || stub[31] != 0x06)                               { SetDetail(detail, cap, "stub_skip_type"); return 52; }
    if (stub[32] != 0x59 || stub[33] != 0x5A || stub[34] != 0x9D)           { SetDetail(detail, cap, "stub_restore"); return 53; }
    if (stub[35] != 0xE9)                                                   { SetDetail(detail, cap, "stub_jmp_opcode"); return 54; }
    if (StubJumpTarget(stub, kStubEntryVa) != kResumeVa)                    { SetDetail(detail, cap, "stub_jmp_target"); return 55; }
    if (!StubFieldsConsistent(stub, kStubEntryVa, kTrackedMaskDefault))     { SetDetail(detail, cap, "stub_not_consistent"); return 56; }
    // ... and a stub built for ANOTHER address must not claim to be this one: BOTH rel32 fields are
    // functions of the stub's own address, so a relocated copy is a DIFFERENT stub.
    if (StubJumpTarget(stub, kStubEntryVa + 0x10000000u) == kResumeVa)      { SetDetail(detail, cap, "rel32_is_not_address_free"); return 57; }
    if (StubGateTarget(stub, kStubEntryVa + 0x10000000u) == (unsigned)(ULONG_PTR)&LpHitGate) {
        SetDetail(detail, cap, "call_rel32_is_not_address_free"); return 58;
    }
    {
        unsigned char far_[kStubLen];
        BuildStub(far_, 0x70000000u, kTrackedMaskDefault);
        if (StubJumpTarget(far_, 0x70000000u) != kResumeVa)                 { SetDetail(detail, cap, "rel32_far_target"); return 59; }
        if (StubGateTarget(far_, 0x70000000u) != (unsigned)(ULONG_PTR)&LpHitGate) {
            SetDetail(detail, cap, "call_rel32_far_target"); return 60;
        }
        if (far_[36] == stub[36] && far_[37] == stub[37] &&
            far_[38] == stub[38] && far_[39] == stub[39])                   { SetDetail(detail, cap, "rel32_identical_bytes"); return 61; }
        // ... and the relocated stub differs from the site stub in its CALL field too
        bool callSame = true;
        for (unsigned i = kStubCallOff; i < kStubCallOff + 4u; ++i) if (far_[i] != stub[i]) { callSame = false; break; }
        if (callSame)                                                       { SetDetail(detail, cap, "call_rel32_identical_bytes"); return 62; }
        // the WRAP case: an address below the target still resolves modulo 2^32
        unsigned char wrap[kStubLen];
        BuildStub(wrap, 0xFF000000u, kTrackedMaskDefault);
        if (StubJumpTarget(wrap, 0xFF000000u) != kResumeVa)                 { SetDetail(detail, cap, "rel32_wrap"); return 63; }
        if (StubGateTarget(wrap, 0xFF000000u) != (unsigned)(ULONG_PTR)&LpHitGate) {
            SetDetail(detail, cap, "call_rel32_wrap"); return 64;
        }
    }
    // THE MASK IS *NOT* IN THE STUB, AND THAT IS THE DESIGN: the configured set is applied by
    // `LpHitGate` (in C, where it can also be reconciled against what happened), so two builds with
    // different masks emit the SAME bytes - and the emitted bytes carry no slot policy at all that
    // could drift from `g_trackedMask`.
    {
        unsigned char other[kStubLen];
        BuildStub(other, kStubEntryVa, 0x01u);
        for (unsigned i = 0; i < kStubLen; ++i) if (other[i] != stub[i])     { SetDetail(detail, cap, "stub_carries_the_mask"); return 65; }
        if (StubFieldsConsistent(other, kStubEntryVa, 0x01u) !=
            StubFieldsConsistent(stub, kStubEntryVa, kTrackedMaskDefault))   { SetDetail(detail, cap, "mask_changes_consistency"); return 66; }
    }
    // 7b. SITE 2: its pins, its two arms and its emitted stub. Same rule as site
    // 1's block above: every constant this site's guards and emitter rest on is re-derived here, so a
    // pin that drifted from the binary fails the BUILD rather than a match.
    if (kNameSiteVa != 0x004A080Du || kNameSiteSteal != 5u)                         { SetDetail(detail, cap, "name_site_va"); return 80; }
    // *** THE NAME WINDOW DOES *NOT* END ON AN INSTRUCTION BOUNDARY, AND THAT IS THE ONE PLACE THIS
    // SITE DIFFERS FROM SITE 1. *** The five stolen bytes are `FF 75 34 E8 E7` - the head of ARM B's
    // EIGHT-byte pair (`0x004A080D..0x004A0814`) - so the arm's own continuation `0x004A0815` lies
    // three bytes PAST the window's end (0x004A0812) and the orphaned tail `49 FC FF` is DEAD CODE:
    // the stub never returns to it (nothing in the image branches to 0x004A0812 - the only two jumps
    // into ARM B are 0x004A07F4 and 0x004A0800, both to 0x004A080D). The resume address is therefore
    // pinned against the ARM's own end, not against the window's, and the window's tail is pinned as
    // part of `kNameSiteBytes` above.
    if (kNameResumeVa != 0x004A0815u || kNameResumeVa != kNameSiteVa + 8u)           { SetDetail(detail, cap, "name_resume_va"); return 81; }
    if (kNameArmAVa != 0x004A0817u)                                                 { SetDetail(detail, cap, "name_arm_a_va"); return 82; }
    // THE ADDRESS THE NAME SITE'S WHOLE SAFETY RESTS ON: the copy base is `[ebp+8]` and the slot
    // index is the copy's `+0x98`, so the gate reads `[ebp+0xA0]` - and ARM A's own operand IS the
    // IAT slot the stub emits (the agreement that was missing between a pin and its guard before).
    if (kSlotCopyBase != kSlotCopyType || kSlotCopyIndex != kSlotCopyBase + kSlotIndex ||
        kSlotCopyIndex != 0xA0u)                                                    { SetDetail(detail, cap, "copy_index_field"); return 85; }
    if (kSlotCopyName != kSlotCopyBase + 0x04u || kSlotCopyDiff != kSlotCopyBase + 0x2Cu) { SetDetail(detail, cap, "copy_fields"); return 86; }
    if (((unsigned)kNameArmABytes[7] | ((unsigned)kNameArmABytes[8] << 8u) |
         ((unsigned)kNameArmABytes[9] << 16u) | ((unsigned)kNameArmABytes[10] << 24u)) != kNameCopyFnIatVa) {
        SetDetail(detail, cap, "name_iat_operand"); return 87;
    }
    // THE LOCALISER POPS ITS OWN ARGUMENT (`ret 4`), which is why the stub's ARM B replay must NOT
    // `add esp,4` after it - and the same byte decides ARM A's `add esp,0xC` (cdecl: `wcscpy_s`)
    if (kLocalizerVa != 0x004651FCu || kLocalizerRetBytes[0] != 0xC2 || kLocalizerRetBytes[1] != 0x04) { SetDetail(detail, cap, "localizer_ret_4"); return 88; }
    if (lstrcmpA(GuardName(kGuardNameSlotCopy), "name_slot_copy") != 0)             { SetDetail(detail, cap, "guard_name_8"); return 93; }
    if (kNameStubLen != 49u)                                                        { SetDetail(detail, cap, "stub_length"); return 95; }
    if (kNameStubCallVa != 3u || kNameStubArmAJumpVa != 31u || kNameStubArmBJumpVa != 44u ||
        kNameStubArmAVa != 17u || kNameStubArmBVa != 36u || kNameStubLocalizerCallVa != 39u) { SetDetail(detail, cap, "name_stub_offsets"); return 96; }
    if (kExtraSiteCount != 2u || g_extra[0].va != kNameSiteVa || g_extra[0].steal != kNameSiteSteal ||
        g_extra[0].stubLen != kNameStubLen || g_extra[0].resumeVa != kNameResumeVa ||
        g_extra[0].window != kNameSiteBytes || g_extra[0].build != BuildNameStub ||
        g_extra[0].stubOk != NameStubFieldsConsistent || g_extra[0].gateVa != NameGateVaFn ||
        g_extra[1].va != kHostCardSiteVa || g_extra[1].steal != kHostCardSiteSteal ||
        g_extra[1].stubLen != kHostCardStubLen || g_extra[1].resumeVa != kHostCardResumeVa ||
        g_extra[1].window != kHostCardSiteBytes || g_extra[1].build != BuildHostCardStub ||
        g_extra[1].signature != HostCardSignatureOk ||
        g_extra[1].stubOk != HostCardStubFieldsConsistent || g_extra[1].gateVa != HostCardGateVaFn) {
        SetDetail(detail, cap, "site_table_row"); return 97;
    }
    if (kHostCardSiteVa != 0x004A06A2u || kHostCardSiteSteal != 6u ||
        kHostCardResumeVa != 0x004A06A8u || kHostCardStubLen != 31u ||
        kHostCardStubCallVa != 12u || kHostCardStubJumpVa != 26u ||
        kHostCardSiteBytes[0] != 0x8Bu || kHostCardSiteBytes[1] != 0x45u ||
        kHostCardSiteBytes[2] != 0x08u || kHostCardSiteBytes[3] != 0x8Bu ||
        kHostCardSiteBytes[4] != 0x70u || kHostCardSiteBytes[5] != 0x1Cu ||
        kHostCardResumeBytes[0] != 0x8Bu || kHostCardResumeBytes[1] != 0x41u ||
        kHostCardResumeBytes[2] != 0x08u || kHostCardRangeCheckBytes[0] != 0x3Bu ||
        kHostCardRangeCheckBytes[1] != 0xF0u || kHostCardRangeCheckBytes[2] != 0x73u ||
        kHostCardRangeCheckBytes[3] != 0x54u || kHostSelectionCatalogueCount != 8u ||
        kHostSelectionCatalogueStride != 4u) {
        SetDetail(detail, cap, "host_card_identity_pins"); return 119;
    }
    // ... and the emitted stub, decoded from its own bytes at its own site address
    {
        unsigned char ns[kNameStubLen];
        for (unsigned i = 0; i < kNameStubLen; ++i) ns[i] = 0;
        if (BuildNameStub(ns, kNameSiteVa, kTrackedMaskDefault) != kNameStubLen)    { SetDetail(detail, cap, "name_stub_build"); return 98; }
        if (!NameStubFieldsConsistent(ns, kNameSiteVa, kTrackedMaskDefault))        { SetDetail(detail, cap, "name_stub_not_consistent"); return 99; }
        if (Rel32Target(ns, kNameStubCallVa, kNameSiteVa) != (unsigned)(ULONG_PTR)&LpNameGate) { SetDetail(detail, cap, "name_stub_gate_target"); return 100; }
        if (Rel32Target(ns, kNameStubArmAJumpVa, kNameSiteVa) != kNameResumeVa ||
            Rel32Target(ns, kNameStubArmBJumpVa, kNameSiteVa) != kNameResumeVa)     { SetDetail(detail, cap, "name_stub_resume"); return 101; }
        if (Rel32Target(ns, kNameStubLocalizerCallVa, kNameSiteVa) != kLocalizerVa) { SetDetail(detail, cap, "name_stub_localizer_target"); return 102; }
        if (Rel32Target(ns, kNameStubCallVa, kNameSiteVa + 0x10000000u) == (unsigned)(ULONG_PTR)&LpNameGate) { SetDetail(detail, cap, "name_rel32_address_free"); return 103; }
        {   // ARM A inside the stub is the ENGINE's own bytes, including the IAT operand
            for (unsigned i = 0; i < 6u; ++i) if (ns[17u + i] != kNameArmABytes[i]) { SetDetail(detail, cap, "name_stub_arm_a"); return 104; }
            for (unsigned i = 0; i < 4u; ++i) if (ns[24u + i] != kNameArmABytes[7u + i]) { SetDetail(detail, cap, "name_stub_iat"); return 105; }
            for (unsigned i = 0; i < 3u; ++i) if (ns[28u + i] != kNameArmABytes[11u + i]) { SetDetail(detail, cap, "name_stub_arm_a_tail"); return 106; }
            if (ns[36] != 0xFF || ns[37] != 0x75 || ns[38] != 0x34) { SetDetail(detail, cap, "name_stub_arm_b"); return 107; }
            unsigned char other[kNameStubLen];
            BuildNameStub(other, kNameSiteVa, 0x01u);
            for (unsigned i = 0; i < kNameStubLen; ++i) if (other[i] != ns[i]) { SetDetail(detail, cap, "name_stub_carries_the_mask"); return 108; }
        }
        // The windows are disjoint: the builder, name formatter and host-card detail reader each
        // have their own entry, and none overlaps the game-state telemetry's pinned row-renderer tail.
        if (!(kSiteVa + kSiteSteal <= kNameSiteVa || kNameSiteVa + kNameSiteSteal <= kSiteVa) ||
            !(kSiteVa + kSiteSteal <= kHostCardSiteVa || kHostCardSiteVa + kHostCardSiteSteal <= kSiteVa) ||
            !(kNameSiteVa + kNameSiteSteal <= kHostCardSiteVa || kHostCardSiteVa + kHostCardSiteSteal <= kNameSiteVa) ||
            !(kSiteVa + kSiteSteal <= 0x0048FD18u || 0x0048FD18u + 5u <= kSiteVa) ||
            !(kNameSiteVa + kNameSiteSteal <= 0x0048FD18u || 0x0048FD18u + 5u <= kNameSiteVa) ||
            !(kHostCardSiteVa + kHostCardSiteSteal <= 0x0048FD18u || 0x0048FD18u + 5u <= kHostCardSiteVa)) {
            SetDetail(detail, cap, "site_windows_overlap"); return 118;
        }
        Ev("stub site2 0x%08X len=%u gate=0x%08X resume=0x%08X arm_a=%s arm_b=%s",
           kNameSiteVa, kNameStubLen, (unsigned)(ULONG_PTR)&LpNameGate, kNameResumeVa,
           NameStubFieldsConsistent(ns, kNameSiteVa, kTrackedMaskDefault) ? "engine" : "BAD",
           Rel32Target(ns, kNameStubArmBJumpVa, kNameSiteVa) == kNameResumeVa ? "engine" : "BAD");
    }
    // SITE 4 keeps the engine's two identity-load instructions and substitutes only the register
    // consumed by its existing type-7 group bounds check.
    {
        unsigned char hs[kHostCardStubLen];
        unsigned char moved[kHostCardStubLen];
        for (unsigned i = 0u; i < kHostCardStubLen; ++i) hs[i] = moved[i] = 0u;
        if (BuildHostCardStub(hs, kHostCardSiteVa, kTrackedMaskDefault) != kHostCardStubLen ||
            !HostCardStubFieldsConsistent(hs, kHostCardSiteVa, kTrackedMaskDefault)) {
            SetDetail(detail, cap, "host_card_stub_build"); return 120;
        }
        if (Rel32Target(hs, kHostCardStubCallVa, kHostCardSiteVa) !=
                (unsigned)(ULONG_PTR)&LpHostCardIdentity ||
            Rel32Target(hs, kHostCardStubJumpVa, kHostCardSiteVa) != kHostCardResumeVa) {
            SetDetail(detail, cap, "host_card_stub_targets"); return 121;
        }
        BuildHostCardStub(moved, 0x70000000u, kTrackedMaskDefault);
        if (!HostCardStubFieldsConsistent(moved, 0x70000000u, kTrackedMaskDefault) ||
            Rel32Target(moved, kHostCardStubCallVa, 0x70000000u) !=
                (unsigned)(ULONG_PTR)&LpHostCardIdentity ||
            Rel32Target(moved, kHostCardStubJumpVa, 0x70000000u) != kHostCardResumeVa) {
            SetDetail(detail, cap, "host_card_stub_relocation"); return 122;
        }
        Ev("stub host card 0x%08X len=%u gate=0x%08X resume=0x%08X identity=register_only",
           kHostCardSiteVa, kHostCardStubLen, (unsigned)(ULONG_PTR)&LpHostCardIdentity,
           kHostCardResumeVa);
    }
    // 8. the row mapper's two arms, modelled from the engine's own bytes. The buffer must cover the
    // mapper's OWN furthest field (`+0xD98`), not merely the slot array's head: a shorter buffer
    // reads committed stack memory that is not the object, which is how this check first failed.
    {
        static unsigned fake[0x1000 / 4];
        for (unsigned i = 0; i < sizeof(fake) / sizeof(fake[0]); ++i) fake[i] = 0;
        const unsigned gi = (unsigned)(ULONG_PTR)fake;
        for (unsigned s = 0; s <= kSlotIndexMax; ++s) {
            const unsigned got = RowIndexForSlot(gi, s);
            if (got != s) {
                char msg[96];
                wsprintfA(msg, "mapper_direct s=%u got=%u gi=0x%08X", s, got, gi);
                SetDetail(detail, cap, msg);
                return 61;
            }
        }
        fake[kGiMirrorField / 4u] = 1u;
        fake[0] = 0u;
        for (unsigned s = 0; s <= kSlotIndexMax; ++s) {
            const unsigned want = ((7u - s) / 2u) + s;
            if (RowIndexForSlot(gi, s) != want)                             { SetDetail(detail, cap, "mapper_mirror"); return 62; }
        }
        fake[0] = 0x60u;
        if (RowIndexForSlot(gi, 1u) != 1u)                                  { SetDetail(detail, cap, "mapper_flags"); return 63; }
        if (RowIndexForSlot(gi, 8u) != 8u)                                  { SetDetail(detail, cap, "mapper_bound"); return 64; }
    }
    // 9. this module's window is DISJOINT from the game-state telemetry's pinned renderer tail, which the other
    // modules in this project also refuse to touch.
    {
        const unsigned kObsTailVa = 0x0048FD18u;
        const unsigned kObsTailLen = 5u;
        if (!(kSiteVa + kSiteSteal <= kObsTailVa || kObsTailVa + kObsTailLen <= kSiteVa)) {
            SetDetail(detail, cap, "game_state_window_overlap"); return 65;
        }
    }
    // Test site patchability for readable and executable-readable pages and refuse
    // uncommitted, guarded or inaccessible pages. The test owns and releases them.
    {
        char pw[64];
        struct ProbeCase { const char* label; DWORD protect; unsigned mem; bool wantOk; const char* wantWhy; };
        const ProbeCase cases[] = {
            { "readonly",     PAGE_READONLY,                   MEM_COMMIT | MEM_RESERVE, true,  "" },
            { "executeread",  PAGE_EXECUTE_READ,               MEM_COMMIT | MEM_RESERVE, true,  "" },
            { "reserved",     PAGE_NOACCESS,                   MEM_RESERVE,              false, "site_uncommitted" },
            { "guard",        PAGE_READWRITE | PAGE_GUARD,     MEM_COMMIT | MEM_RESERVE, false, "site_guard_page" },
            { "noaccess",     PAGE_NOACCESS,                   MEM_COMMIT | MEM_RESERVE, false, "site_noaccess" }
        };
        const unsigned n = sizeof(cases) / sizeof(cases[0]);
        for (unsigned i = 0; i < n; ++i) {
            void* page = VirtualAlloc(0, 4096, cases[i].mem, cases[i].protect);
            if (!page) { SetDetail(detail, cap, "probe_alloc"); return 67; }
            pw[0] = '\0';
            const bool got = SitePatchable((unsigned)(ULONG_PTR)page, kSiteSteal, pw, sizeof(pw));
            Ev("guard range_checked probe prot=%s patchable=%u why=%s (want %u/%s)",
               cases[i].label, got ? 1u : 0u, (got ? "-" : pw), cases[i].wantOk ? 1u : 0u,
               (cases[i].wantWhy[0] ? cases[i].wantWhy : "-"));
            VirtualFree(page, 0, MEM_RELEASE);
            if (got != cases[i].wantOk) { SetDetail(detail, cap, "probe_verdict"); return 68; }
            if (!got && lstrcmpA(pw, cases[i].wantWhy) != 0) {
                char msg[96];
                wsprintfA(msg, "probe_why i=%u got=[%s] want=[%s]", i, pw, cases[i].wantWhy);
                SetDetail(detail, cap, msg);
                return 69;
            }
            if (got && pw[0] != '\0') { SetDetail(detail, cap, "probe_why_not_cleared"); return 70; }
        }
        // ... and a window that runs off the end of a committed page is refused, not read. The window
        // is five bytes in the real module, but the probe must not assume it stays inside one page:
        // this test reserves TWO pages and commits only the FIRST, so the crossing page is
        // deterministically uncommitted (it is this test's own reservation, nothing else's).
        void* two = VirtualAlloc(0, 8192, MEM_RESERVE, PAGE_NOACCESS);
        if (!two) { SetDetail(detail, cap, "probe_alloc2"); return 71; }
        void* firstPage = VirtualAlloc(two, 4096, MEM_COMMIT, PAGE_READONLY);
        if (firstPage != two) { VirtualFree(two, 0, MEM_RELEASE); SetDetail(detail, cap, "probe_commit2"); return 71; }
        pw[0] = '\0';
        const bool spanOk = SitePatchable((unsigned)(ULONG_PTR)two + 4094u, 5u, pw, sizeof(pw));
        Ev("guard range_checked probe prot=span_over_region_end patchable=%u why=%s (want 0)",
           spanOk ? 1u : 0u, (spanOk ? "-" : pw));
        VirtualFree(two, 0, MEM_RELEASE);
        if (spanOk) { SetDetail(detail, cap, "probe_span_accepted"); return 72; }
        if (lstrcmpA(pw, "site_uncommitted") != 0) { SetDetail(detail, cap, "probe_span_why"); return 73; }
    }
    // Check the log-path boundary on synthetic paths in both directions.
    {
        const char* const ownDir  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules";
        const char* const inside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modules\\loading_rows_logs\\loading_rows-1.log";
        const char* const upper   = "C:\\PROGRAM FILES (X86)\\STEAM\\STEAMAPPS\\COMMON\\GAME\\MODULES\\LOADING_ROWS_LOGS\\LOADING_ROWS-1.LOG";
        const char* const beside  = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\other\\loading_rows-1.log";
        const char* const sibling = "C:\\Program Files (x86)\\Steam\\steamapps\\common\\Game\\modulesX\\loading_rows-1.log";
        if (!UnderSelfDir(ownDir, ownDir))  { SetDetail(detail, cap, "own_dir_not_inside_itself"); return 74; }
        if (!UnderSelfDir(inside, ownDir))  { SetDetail(detail, cap, "own_dir_steam_not_allowed"); return 75; }
        if (!UnderSelfDir(upper, ownDir))   { SetDetail(detail, cap, "own_dir_prefix_case_sensitive"); return 76; }
        if (UnderSelfDir(beside, ownDir))   { SetDetail(detail, cap, "steam_path_outside_allowed"); return 77; }
        if (UnderSelfDir(sibling, ownDir))  { SetDetail(detail, cap, "prefix_not_whole_component"); return 78; }
    }
    SetDetail(detail, cap, "ok");
    return 0;
}

// ---- the slot list: the safety property, case by case -----------------------
int SlotListSelfTest(unsigned* detail, char* text, unsigned cap) {
    *detail = 0;
    if (text && cap) text[0] = '\0';
    struct Case { const char* v; bool ok; unsigned mask; const char* why; };
    const Case cases[] = {
        { "1,2",        true,  0x06u, "" },
        { "1",          true,  0x02u, "" },
        { "0",          true,  0x01u, "" },
        { "0,1,2",      true,  0x07u, "" },
        { "1, 2",       true,  0x06u, "" },
        { " 1 ; 2 ",    true,  0x06u, "" },
        { "3,4,5,6,7",  true,  0xF8u, "" },
        { "",           false, 0u,    "empty" },
        { " ",          false, 0u,    "empty" },
        { "8",          false, 0u,    "entry_out_of_range" },
        { "9",          false, 0u,    "entry_out_of_range" },
        { "17",         false, 0u,    "entry_out_of_range" },
        { "1,8",        false, 0u,    "entry_out_of_range" },
        { "01",         false, 0u,    "entry_leading_zero" },
        { "0,01",       false, 0u,    "entry_leading_zero" },
        { "x",          false, 0u,    "entry_not_a_number" },
        { "1x",         false, 0u,    "entry_not_a_number" },
        { "-1",         false, 0u,    "entry_not_a_number" },
        { "100",        false, 0u,    "entry_not_a_number" },
        { "0,1,2,3,4,5,6,7,1",  false, 0u,    "too_many_entries" },
        { "0,1,2,3,4,5,6,7,8",  false, 0u,    "entry_out_of_range" }
    };    const unsigned n = sizeof(cases) / sizeof(cases[0]);
    for (unsigned i = 0; i < n; ++i) {
        unsigned mask = 0xDEADBEEFu;
        char why[64];
        why[0] = '\0';
        const int rc = ParseSlotList(cases[i].v, &mask, why, sizeof(why));
        const bool ok = (rc == 0);
        if (ok != cases[i].ok) { *detail = 1u + i; if (text && cap) lstrcpynA(text, cases[i].v, cap); return 1; }
        if (ok && mask != cases[i].mask) { *detail = 100u + i; if (text && cap) lstrcpynA(text, cases[i].v, cap); return 1; }
        if (!ok && lstrcmpA(why, cases[i].why) != 0) {
            char msg[200];
            wsprintfA(msg, "SLOTTRACE i=%u v=[%s] rc=%d why=[%s] want=[%s]",
                      i, cases[i].v, rc, why, cases[i].why);
            lstrcpynA(text, msg, cap);
            *detail = 200u + i;
            return 1;
        }
        // A REFUSED VALUE MUST NOT BE WRITTEN: the caller's mask is left at zero, never partially
        // accumulated - a half-built mask is exactly the silent misconfiguration the strict parser
        // exists to prevent.
        if (!ok && mask != 0u) { *detail = 300u + i; return 1; }
    }
    // THE SPELLING BOUND, tested with a value that is legal in every OTHER respect (one entry, well
    // under the entry limit): exactly `kSlotsListMax` characters is accepted, one byte past it is
    // `too_long`. Building it this way is the point - a longer string would trip `too_many_entries`
    // first and the bound would never be exercised.
    {
        char long_[kSlotsListMax + 8u];
        long_[0] = '1';
        for (unsigned i = 1; i < kSlotsListMax; ++i) long_[i] = ',';
        long_[kSlotsListMax] = '\0';
        unsigned mask = 0;
        char why[64];
        if (ParseSlotList(long_, &mask, why, sizeof(why)) != 0) { *detail = 400u; return 1; }
        if (mask != 0x02u) { *detail = 403u; return 1; }
        long_[kSlotsListMax] = ',';
        long_[kSlotsListMax + 1u] = '\0';
        if (ParseSlotList(long_, &mask, why, sizeof(why)) == 0) { *detail = 401u; return 1; }
        if (lstrcmpA(why, "too_long") != 0) { *detail = 402u; return 1; }
    }
    if (text && cap) lstrcpynA(text, "ok", cap);
    return 0;
}

// ---- the carrier reader, on REAL files --------------------------------------
// The case tables live at FILE scope: a `goto done` may not jump across an initialisation, and the
// table is a constant of the check rather than of the run.
struct CfgCase { const char* t; unsigned wantEnable; const char* wantEnableSrc;
                 unsigned wantMask; const char* wantSlotsSrc; const char* wantSlotsWhy; };
const CfgCase kCfgCases[] = {
    { "",                                            0u, "config_section_missing", 0x06u, "config_section_missing", "" },
    { "[loading_rows]\n",                            0u, "config_key_missing",   0x06u, "config_key_missing", "" },
    { "[other]\nenable=1\n",                         0u, "config_section_missing", 0x06u, "config_section_missing", "" },
    { "[loading_rows]\nenable=1\n",                  1u, "config_file_on",       0x06u, "config_key_missing", "" },
    { "[loading_rows]\nenable=0\n",                  0u, "config_file_off",      0x06u, "config_key_missing", "" },
    // A malformed enable aborts the file, leaving slots at its compiled default.
    { "[loading_rows]\nenable=on\n",                 0u, "config_malformed",     0x06u, "config_absent", "" },
    { "[loading_rows]\nslots=3,4\nenable=on\n",      0u, "config_malformed",     0x06u, "config_absent", "" },    { "[loading_rows]\nenable=1\nslots=1,2\n",       1u, "config_file_on",       0x06u, "config_file_set", "" },
    { "[loading_rows]\nenable=1\nslots=0,1,2\n",     1u, "config_file_on",       0x07u, "config_file_set", "" },
    { "[loading_rows]\nenable=1\nslots=8\n",         1u, "config_file_on",       0x06u, "config_malformed", "entry_out_of_range" },
    { "[loading_rows]\nenable=1\nslots=x\n",         1u, "config_file_on",       0x06u, "config_malformed", "entry_not_a_number" },
    { "[loading_rows]\nenable=1\nslots=01\n",        1u, "config_file_on",       0x06u, "config_malformed", "entry_leading_zero" },
    { "[loading_rows]\nenable=1\nslots=\n",          1u, "config_file_on",       0x06u, "config_malformed", "empty" },
    { "[loading_rows]\n; enable=0\nenable=1\n# slots=0\nslots=2\n", 1u, "config_file_on", 0x04u, "config_file_set", "" },
    { "[loading_rows]\nenable=0\nenable=1\n",        0u, "config_file_off",      0x06u, "config_key_missing", "" },
    { "[loading_rows]\nslots=3,4\nenable=1\n",       1u, "config_file_on",       0x18u, "config_file_set", "" }
};
const unsigned kCfgCaseCount = sizeof(kCfgCases) / sizeof(kCfgCases[0]);

int ConfigSwitchSelfTest(unsigned* detail, char* text, unsigned cap) {
    *detail = 0;
    if (text && cap) text[0] = '\0';
    // The state must be the state the test found, because this test drives real globals.
    const unsigned savedEnable = g_enable;
    const bool savedEnableSet = g_enableSet;
    const char* savedEnableSrc = g_enableSrc;
    const unsigned savedProductRequired = g_productSessionRequired;
    const char* savedProductSrc = g_productSessionRequiredSrc;
    const unsigned savedMask = g_trackedMask;
    const bool savedSlotsSet = g_slotsSet;
    const char* savedSlotsSrc = g_slotsSrc;
    char savedRaw[64];
    lstrcpynA(savedRaw, g_slotsRaw, sizeof(savedRaw));
    char savedWhy[64];
    lstrcpynA(savedWhy, g_slotsWhy, sizeof(savedWhy));
    // ALL locals are declared HERE, before the first `goto done`: C++ forbids a jump across an
    // initialisation, and the cleanup block below must be reachable from every refusal.

    char leaf[MAX_PATH];
    leaf[0] = '\0';
    const CfgCase* cases = kCfgCases;

    static char big[kConfigReadMax + 128];

    if (!BuildTestPath()) { *detail = 1u; goto done; }
    lstrcpynA(leaf, g_testPath, sizeof(leaf));

    // 1. the documented path resolves, and the test leaf is its SIBLING in the same directory
    if (!ResolveConfigPath()) { *detail = 2u; goto done; }
    {
        const char* tail = g_configPath;
        for (const char* p = g_configPath; *p; ++p) {
            if (p[0] == '\\' && p[1] == 'l' && p[2] == 's' && p[3] == 's' && p[4] == '\\') { tail = p + 1; break; }
        }
        if (lstrcmpiA(tail, "lss\\loading_rows_config.ini") != 0) { *detail = 3u; goto done; }
        unsigned leafDir = 0xFFFFFFFFu, cfgDir = 0xFFFFFFFFu;
        for (unsigned i = 0; leaf[i]; ++i) if (leaf[i] == '\\') leafDir = i;
        for (unsigned i = 0; g_configPath[i]; ++i) if (g_configPath[i] == '\\') cfgDir = i;
        if (leafDir == 0xFFFFFFFFu || leafDir != cfgDir) { *detail = 4u; goto done; }
        for (unsigned i = 0; i < cfgDir; ++i) if (leaf[i] != g_configPath[i]) { *detail = 5u; goto done; }
    }

    // 2. every shape, with the compiled default as the fail direction
    for (unsigned i = 0; i < kCfgCaseCount; ++i) {
        if (!WriteConfigAt(leaf, cases[i].t)) { *detail = 10u + i; goto done; }
        LoadConfigAt(leaf);

        // EVERY refusal names the case AND the two values that disagree, so a failing check is
        // diagnosable from one line instead of from a re-run with prints added.
        unsigned whyCode = 0u;
        char whyMsg[220];
        whyMsg[0] = '\0';
        if (g_enable != cases[i].wantEnable) {
            whyCode = 20u + i;
            wsprintfA(whyMsg, "enable=%u want=%u t=[%s]", g_enable, cases[i].wantEnable, cases[i].t);
        } else if (lstrcmpA(g_enableSrc, cases[i].wantEnableSrc) != 0) {
            whyCode = 40u + i;
            wsprintfA(whyMsg, "enable_src=[%s] want=[%s] t=[%s]", g_enableSrc, cases[i].wantEnableSrc, cases[i].t);
        } else if (g_trackedMask != cases[i].wantMask) {
            whyCode = 60u + i;
            wsprintfA(whyMsg, "mask=0x%02X want=0x%02X slots_src=[%s] slots_why=[%s] t=[%s]",
                      g_trackedMask, cases[i].wantMask, g_slotsSrc, g_slotsWhy, cases[i].t);
        } else if (lstrcmpA(g_slotsSrc, cases[i].wantSlotsSrc) != 0) {
            whyCode = 80u + i;
            wsprintfA(whyMsg, "slots_src=[%s] want=[%s] t=[%s]", g_slotsSrc, cases[i].wantSlotsSrc, cases[i].t);
        } else if (lstrcmpA(g_slotsWhy, cases[i].wantSlotsWhy) != 0) {
            whyCode = 100u + i;
            wsprintfA(whyMsg, "slots_why=[%s] want=[%s] t=[%s]", g_slotsWhy, cases[i].wantSlotsWhy, cases[i].t);
        }
        if (whyCode != 0u) {
            *detail = whyCode;
            if (text && cap) lstrcpynA(text, whyMsg, cap);
            goto done;
        }
        if (cap) {
            wsprintfA(whyMsg, "CFGTRACE i=%u en=%u esrc=[%s] mask=0x%02X ssrc=[%s] swhy=[%s]",
                      i, g_enable, g_enableSrc, g_trackedMask, g_slotsSrc, g_slotsWhy);
            lstrcpynA(text, whyMsg, cap);
        }
    }
    // 3. the whole file is bounded: a carrier past the read window keeps the compiled default
    {
        unsigned k = 0;
        for (; k < kConfigReadMax + 32u; ++k) big[k] = ';';
        big[k] = '\0';
        lstrcatA(big, "\n[loading_rows]\nenable=1\n");
        if (!WriteConfigAt(leaf, big)) { *detail = 150u; goto done; }
        LoadConfigAt(leaf);
        if (g_enable != 0u || lstrcmpA(g_enableSrc, "config_section_missing") != 0) { *detail = 151u; goto done; }
    }
    // 4. an absent file is `config_absent`, never an accidental OFF
    {
        DeleteFileA(leaf);
        LoadConfigAt(leaf);
        if (lstrcmpA(g_enableSrc, "config_absent") != 0) { *detail = 152u; goto done; }
        if (lstrcmpA(g_slotsSrc, "config_absent") != 0) { *detail = 153u; goto done; }
        if (g_enable != kEnableDefault || g_trackedMask != kTrackedMaskDefault) { *detail = 154u; goto done; }
    }
    // 5. the scratch leaf is gone again: this module never leaves a file behind
    if (GetFileAttributesA(leaf) != INVALID_FILE_ATTRIBUTES) { *detail = 155u; goto done; }

done:
    DeleteFileA(leaf);
    g_enable = savedEnable;
    g_enableSet = savedEnableSet;
    g_enableSrc = savedEnableSrc;
    g_productSessionRequired = savedProductRequired;
    g_productSessionRequiredSrc = savedProductSrc;
    g_trackedMask = savedMask;
    g_slotsSet = savedSlotsSet;
    g_slotsSrc = savedSlotsSrc;
    lstrcpynA(g_slotsRaw, savedRaw, sizeof(g_slotsRaw));
    lstrcpynA(g_slotsWhy, savedWhy, sizeof(g_slotsWhy));
    if (*detail == 0u) { if (text && cap) lstrcpynA(text, "ok", cap); return 0; }
    if (text && cap) wsprintfA(text, "case=%u", *detail);
    return 1;
}

// The executed/decode cases. `wantEax` is what the ENGINE's continuation must see in EAX, and
// `wantHit` says whether this module's handler must have run (i.e. whether the slot was substituted).
//
// wantKind expects a refusal for a tracked non-allowed participant. A configured
// but refused row preserves EAX and increments the named refusal; an unconfigured
// row takes the engine path without a kind refusal.
struct ExecCase { unsigned slot; int type; unsigned index; unsigned wantEax; unsigned wantHit;
                  unsigned wantKind; };
const ExecCase kExecCases[] = {
    { 1u, 1, 1u, 0u, 1u, 0u },      // TRACKED (a companion slot, LOCAL): substituted
    { 2u, 1, 2u, 0u, 1u, 0u },      // TRACKED, LOCAL
    { 1u, 0, 1u, 0u, 1u, 0u },      // TRACKED, local-owned type the engine already accepts: still 0
    // THE HOST ROW ITSELF (array slot 0, index 0): `playerType` 0 is the OTHER accepted shape, and it
    // gets its own driving case so the accept direction is proved for BOTH local values, not just the
    // companions' 1. It is NOT "tracked" - index 0 is outside `slots=1,2` - so the verdict is 0 for the
    // mask's reason; what the row measures is that the kind guard does not interfere with it.
    { 0u, 0, 0u, 0u, 0u, 0u },      // the HOST slot: EAX keeps the type
    { 0u, 4, 0u, 4u, 0u, 0u },      // NOT tracked (a mission NPC): untouched
    // *** THE FIVE MISSION-NPC ROWS: tracked-looking indexes, NOT configured, must not be admitted. ***
    { 3u, 1, 3u, 1u, 0u, 0u },
    { 4u, 1, 4u, 1u, 0u, 0u },
    { 5u, 4, 5u, 4u, 0u, 0u },
    { 6u, 1, 6u, 1u, 0u, 0u },
    { 7u, 1, 7u, 1u, 0u, 0u },
    // *** G8: A CONFIGURED INDEX WHOSE PARTICIPANT IS NOT THE MEASURED LOCAL SHAPE. *** These are the
    // cases the Search ON analysis asked for (section 3(b) item (i)): the index mask is TRUE and the
    // module must still refuse. 3 = a real remote human (the peer sitting in a party slot of a
    // matchmade session, and the type `ValidateSlotRaceAndHero` acts on), 4 = a remote spare, 5 = a
    // remote AI. All must take the engine's own path with the type left EXACTLY as it was.
    //
    // TWO PROPERTIES OF THESE ROWS ARE LOAD-BEARING, and both were got wrong before the build's own
    // trace caught them:
    //   * THE INDEX MUST BE ONE THE MASK NAMES (1 or 2 - `slots=1,2`). A row at index 3..7 is refused
    //     by the INDEX test before the kind is ever read, so it would measure the mask and not this
    //     guard (`stub exec debug: case=12 ... kindRefusals=2` - the counter did not move).
    //   * EVERY ROW NEEDS ITS OWN ARRAY SLOT (the first field): sharing one lets a later row's
    //     assignment be read as an earlier row's.
    // The indexes are therefore 1 or 2 while the slots stay distinct.
    { 1u, 3, 1u, 3u, 0u, 1u },      // TRACKED (index 1), REMOTE human: refused
    { 2u, 4, 2u, 4u, 0u, 1u },      // TRACKED (index 2), REMOTE spare
    { 3u, 5, 1u, 5u, 0u, 1u },      // TRACKED (index 1), REMOTE AI
    // Type 2 is local AI but outside the allow-list; type 7 and -1 are not live
    // participants. All retain the engine path.
    { 5u, 2, 2u, 2u, 0u, 1u },      // TRACKED (index 2), local AI family (2): refused by the SAME rule
    { 6u, 7, 1u, 7u, 0u, 1u },      // TRACKED (index 1), the engine's EMPTY slot: refused by kind
    { 7u, -1, 2u, -1u, 0u, 1u }     // TRACKED (index 2), (int)-1: refused by kind
};
const unsigned kExecCaseCount = sizeof(kExecCases) / sizeof(kExecCases[0]);

// ---- the stub, checked in BYTES and the gate, DRIVEN -------------------------
//
// Check the decision gate directly and decode the emitted stub separately.
//
// The direct gate test covers tracked, untracked and unusable GameInfo inputs,
// including the no-write and named-refusal properties.
//
//   (b) THE EMITTED STUB, DECODED. The stub's own bytes are decoded instruction by instruction on this
//       CPU (the same encoding the engine will execute): the two displaced instructions VERBATIM, the
//       entry flags and the two scratch registers saved, `[ebp+0xc]` loaded as the GameInfo, the
//       GATE CALL with its rel32 resolved to `LpHitGate` itself, the `__cdecl` argument drop, the
//       verdict branch, `xor eax,eax`, the skip path's `mov eax,[esi]`, the restores in the order they
//       were pushed, and the jump to 0x004A18E0. The decoder REFUSES any byte it was not written to
//       emit, so a stub that drifted from the documented 40-byte layout fails here instead of in a
//       match.
//
// The decoder checks the byte layout; the gate test checks decisions, counters,
// diagnostics and unchanged engine memory.

// The decoder's own view of one instruction of the stub. The stub is a fixed 40-byte sequence, so the
// decoder is a table walk rather than a disassembler: it matches the emitted bytes against the
// documented skeleton and reports the first byte that does not fit.
struct StubDecode {
    bool ok;
    unsigned stopAt;       // the offset that did not match (when !ok)
    unsigned gateTarget;   // resolved from the CALL's rel32
    unsigned jumpTarget;   // resolved from the final jmp's rel32
    unsigned giArgSel;     // the SIB/displacement selector of the `mov edx,[ebp+disp8]` (`0x0C`)
};

StubDecode DecodeStub(const unsigned char* s, unsigned stubVa) {
    StubDecode d;
    d.ok = false;
    d.stopAt = 0;
    d.gateTarget = 0;
    d.jumpTarget = 0;
    d.giArgSel = 0;
    if (!s) return d;
    //  0.. 4  the two displaced instructions, VERBATIM
    for (unsigned i = 0; i < kSiteSteal; ++i) {
        if (s[i] != kSiteBytes[i]) { d.stopAt = i; return d; }
    }
    //  5.. 7  pushfd ; push edx ; push ecx
    if (s[5] != 0x9C || s[6] != 0x52 || s[7] != 0x51) { d.stopAt = 5; return d; }
    //  8..10  mov edx,[ebp+0xc]   (THE GAMEINFO THE FRAME CARRIES)
    if (s[8] != 0x8B || s[9] != 0x55) { d.stopAt = 8; return d; }
    d.giArgSel = s[10];
    if (d.giArgSel != 0x0C) { d.stopAt = 10; return d; }
    // 11..13  push edx ; push ebx ; push esi   (the three __cdecl arguments, right to left)
    if (s[11] != 0x52 || s[12] != 0x53 || s[13] != 0x56) { d.stopAt = 11; return d; }
    // 14..18  call rel32 -> LpHitGate
    if (s[14] != 0xE8) { d.stopAt = 14; return d; }
    d.gateTarget = StubGateTarget(s, stubVa);
    if (d.gateTarget != (unsigned)(ULONG_PTR)&LpHitGate) { d.stopAt = 14; return d; }
    // 19..21  add esp,12   (cdecl: the CALLER drops the three arguments)
    if (s[19] != 0x83 || s[20] != 0xC4 || s[21] != 0x0C) { d.stopAt = 19; return d; }
    // 22..23  test eax,eax   (THE GATE'S VERDICT)
    if (s[22] != 0x85 || s[23] != 0xC0) { d.stopAt = 22; return d; }
    // 24..25  je +4  (NOT usable -> over the substitution, to the type re-read)
    if (s[24] != 0x74 || s[25] != 0x04) { d.stopAt = 24; return d; }
    // 26..27  xor eax,eax  (THE SUBSTITUTION)
    if (s[26] != 0x33 || s[27] != 0xC0) { d.stopAt = 26; return d; }
    // 28..29  jmp +2  (the substitution path rejoins the epilogue past the re-read)
    if (s[28] != 0xEB || s[29] != 0x02) { d.stopAt = 28; return d; }
    // 30..31  mov eax,[esi]  (the engine's own type, PUT BACK)
    if (s[30] != 0x8B || s[31] != 0x06) { d.stopAt = 30; return d; }
    // 32..34  pop ecx ; pop edx ; popfd   (the restores, in reverse push order)
    if (s[32] != 0x59 || s[33] != 0x5A || s[34] != 0x9D) { d.stopAt = 32; return d; }
    // 35..39  jmp rel32 -> the engine's own continuation
    if (s[35] != 0xE9) { d.stopAt = 35; return d; }
    d.jumpTarget = StubJumpTarget(s, stubVa);
    if (d.jumpTarget != kResumeVa) { d.stopAt = 35; return d; }
    d.ok = true;
    return d;
}

// WHAT THE STUB DOES WITH THE GATE'S ANSWER, as a model of the decoded tail. The decoder has already
// proved the instruction sequence byte for byte, so this function is the SAME claim written once:
//
//   off 22  test eax,eax  ; EAX = the gate's verdict
//   off 24  je +4         ; verdict 0 -> skip the substitution
//   off 26  xor eax,eax   ; verdict 1 -> EAX = 0            (THE SUBSTITUTION)
//   off 30  mov eax,[esi] ; verdict 0 -> EAX = the type the displaced load read  (the engine's path)
//
// THE SELECTOR IS THE GATE'S, NOT A MASK IN THE STUB: `verdict` is what `LpHitGate` returned, and the
// gate applies the configured slot set itself (see the slot-index read there). That is why the type
// is never the selector, and why the five mission-NPC slots (indexes 3..7, type 1 or 4) keep the type
// the engine's skip chain expects and are never listed.
unsigned StubEffect(unsigned char* slotsBase, unsigned slot, unsigned verdict, int* sawType) {
    unsigned char* s = slotsBase + slot * kSlotStride;
    const unsigned type = *(volatile unsigned*)(s + kSlotType);   // mov eax,[esi]
    if (sawType) *sawType = (int)type;
    return verdict ? 0u : type;                                   // xor eax,eax / mov eax,[esi]
}

// ... and the model is anchored to the BYTES that will run: the emission is decoded first, and the
// decode must succeed with its call on the gate and its jump on the engine's continuation, so this
// function's claim cannot survive a stub that drifted from the documented skeleton.
unsigned StubEffectFromBytes(const unsigned char* stub, unsigned stubVa, unsigned char* slotsBase,
                             unsigned slot, unsigned verdict, int* sawType) {
    const StubDecode d = DecodeStub(stub, stubVa);
    if (!d.ok || d.gateTarget != (unsigned)(ULONG_PTR)&LpHitGate || d.jumpTarget != kResumeVa) {
        return 0xFFFFFFFFu;
    }
    return StubEffect(slotsBase, slot, verdict, sawType);
}

// SITES 2 AND 3's "nothing is written" probe: the synthetic region is snapshotted IMMEDIATELY before
// each gate call and compared IMMEDIATELY after it, so a gate that wrote to the objects it read is
// CAUGHT - rather than inferred from one end-of-block comparison, which the test's own setup writes
// into the same region would have made meaningless.
unsigned ProbeNameGate(unsigned frameVa, unsigned char* region, unsigned n, bool* wrote) {
    unsigned char snap[0x800];
    for (unsigned i = 0; i < n; ++i) snap[i] = region[i];
    const unsigned v = LpNameGate(frameVa);
    if (!ArenaSame(region, snap, n)) *wrote = true;
    return v;
}

bool ProductNameGateCase(const char* mode, unsigned index, unsigned expectedVerdict,
                         const char* expectedWhy, unsigned char* copy, unsigned char* region,
                         unsigned regionSize, unsigned frameVa) {
    if (!SetEnvironmentVariableA("LSS_LOADING_ROWS_TEST_SESSION_MODE", mode)) return false;
    // `kSlotCopy*` are offsets from the formatter frame, while `copy` is the object at EBP+8.
    // Store the synthetic object fields at their object-relative offsets.
    *(volatile unsigned*)(copy + kSlotIndex) = index;
    *(volatile unsigned*)(copy + kSlotType) = 1u;
    g_nameSkipLogged = false;
    g_nameSkipWhy[0] = '\0';
    const unsigned oursBefore = g_nameOurs;
    const unsigned vanillaBefore = g_nameVanilla;
    const unsigned withheldBefore = g_nameWithheld;
    const unsigned observedBefore = g_nameObservedMask;
    bool wrote = false;
    const unsigned verdict = ProbeNameGate(frameVa, region, regionSize, &wrote);
    if (verdict != expectedVerdict || wrote) return false;
    if (expectedVerdict != 0u) {
        if (g_nameOurs != oursBefore + 1u || g_nameObservedMask != (observedBefore | (1u << index)))
            return false;
        if (g_nameWithheld != withheldBefore || g_nameVanilla != vanillaBefore) return false;
    } else if (expectedWhy) {
        if (g_nameWithheld != withheldBefore + 1u || g_nameOurs != oursBefore ||
            g_nameObservedMask != observedBefore || lstrcmpA(g_nameSkipWhy, expectedWhy) != 0)
            return false;
    } else {
        // A non-product host-row refusal preserves the native name without being reported as a
        // product denial or a tracked-row skip.
        if (g_nameVanilla != vanillaBefore + 1u || g_nameOurs != oursBefore ||
            g_nameWithheld != withheldBefore || g_nameObservedMask != observedBefore) return false;
    }
    Ev("product name mode=%s slot=%u verdict=%u native_arm_b=%u writes=%u reason=%s",
       mode, index, verdict, verdict == 0u ? 1u : 0u, wrote ? 1u : 0u,
       expectedWhy ? expectedWhy : "none");
    return true;
}

bool ProductNameGateSelfTest(unsigned* detail) {
    if (detail) *detail = 0u;
    const unsigned savedProductRequired = g_productSessionRequired;
    const bool savedInstalled = g_installed;
    const bool savedLogEnabled = g_logEnabled;
    const bool savedLineBuilt = g_nameLineBuilt;
    const bool savedSkipLogged = g_nameSkipLogged;
    const bool savedVanillaLogged = g_nameVanillaLogged;
    const unsigned savedMask = g_trackedMask;
    const unsigned savedHits = g_nameHits, savedOurs = g_nameOurs;
    const unsigned savedVanilla = g_nameVanilla, savedWithheld = g_nameWithheld;
    const unsigned savedSkipLogs = g_nameSkipLogs, savedObserved = g_nameObservedMask;
    char savedWhy[64];
    lstrcpynA(savedWhy, g_nameSkipWhy, sizeof(savedWhy));
    char oldMode[64];
    const DWORD oldModeLength = GetEnvironmentVariableA("LSS_LOADING_ROWS_TEST_SESSION_MODE",
                                                         oldMode, sizeof(oldMode));
    const bool hadOldMode = oldModeLength != 0u && oldModeLength < sizeof(oldMode);

    static unsigned char arena[0x1000];
    for (unsigned i = 0; i < sizeof(arena); ++i) arena[i] = 0u;
    unsigned char* copy = arena + 0x100u;
    unsigned char* name = arena + 0x300u;
    const char* label = "AI Companion 1";
    for (unsigned i = 0; label[i]; ++i) ((unsigned short*)name)[i] = (unsigned short)label[i];
    *(volatile unsigned*)(copy + 0x04u) = (unsigned)(ULONG_PTR)name;
    const unsigned frameVa = (unsigned)(ULONG_PTR)copy - kSlotCopyBase;
    const unsigned char* const region = arena;
    const unsigned regionSize = 0x800u;
    bool ok = true;

    g_installed = true; // drives only the in-memory gate; no hook or game code is installed
    g_logEnabled = false;
    g_nameLineBuilt = false;
    g_trackedMask = kTrackedMaskDefault;
    g_productSessionRequired = 1u;
    if (!ProductNameGateCase("AI_RANDOM_SLOT1", 1u, 1u, 0, copy,
                             (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6501u; ok = false; }
    if (ok && !ProductNameGateCase("AI_CUSTOM_SLOT1", 1u, 1u, 0, copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6502u; ok = false; }
    if (ok && !ProductNameGateCase("AI_RANDOM_SLOT2", 2u, 1u, 0, copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6503u; ok = false; }
    if (ok && !ProductNameGateCase("OPEN_SLOT1", 1u, 0u, "product_slot_not_ai", copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6504u; ok = false; }
    if (ok && !ProductNameGateCase("VANILLA", 1u, 0u, "vanilla_standdown", copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6505u; ok = false; }
    if (ok && !ProductNameGateCase("SOLO", 1u, 0u, "product_mode_not_ai", copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6506u; ok = false; }
    if (ok && !ProductNameGateCase("UNFROZEN", 1u, 0u, "not_frozen", copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6507u; ok = false; }
    if (ok && !ProductNameGateCase("RANDOM_BAD_LEVEL", 1u, 0u, "invalid_snapshot_shape", copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6508u; ok = false; }
    if (ok && !ProductNameGateCase("QUERY_FAIL", 1u, 0u, "query_failed", copy,
                                   (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6509u; ok = false; }
    if (ok) {
        g_productSessionRequired = 0u;
        if (!ProductNameGateCase("VANILLA", 1u, 1u, 0, copy,
                                 (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6510u; ok = false; }
    }
    if (ok) {
        g_productSessionRequired = 1u;
        if (!ProductNameGateCase("AI_RANDOM_SLOT1", 0u, 0u, 0, copy,
                                 (unsigned char*)region, regionSize, frameVa)) { if (detail) *detail = 6511u; ok = false; }
        else Ev("product name host slot: verdict=0 native_arm_b=1 writes=0");
    }

    if (hadOldMode) SetEnvironmentVariableA("LSS_LOADING_ROWS_TEST_SESSION_MODE", oldMode);
    else SetEnvironmentVariableA("LSS_LOADING_ROWS_TEST_SESSION_MODE", 0);
    g_productSessionRequired = savedProductRequired;
    g_installed = savedInstalled;
    g_logEnabled = savedLogEnabled;
    g_nameLineBuilt = savedLineBuilt;
    g_nameSkipLogged = savedSkipLogged;
    g_nameVanillaLogged = savedVanillaLogged;
    g_trackedMask = savedMask;
    g_nameHits = savedHits; g_nameOurs = savedOurs;
    g_nameVanilla = savedVanilla; g_nameWithheld = savedWithheld;
    g_nameSkipLogs = savedSkipLogs; g_nameObservedMask = savedObserved;
    lstrcpynA(g_nameSkipWhy, savedWhy, sizeof(g_nameSkipWhy));
    return ok;
}

int StubExecSelfTest(unsigned* detail) {
    *detail = 0;

    // The buffer's own state is measured, not assumed: `Ev()` SILENTLY DROPS a line once the
    // 4096-byte buffer is full, and a dropped line is indistinguishable from a fact that was never
    // measured. Every section therefore reports its own buffer position.
    Ev("evidence buffer at the start of the RUNTIME section: used=%u of %u",
       g_execEvidenceLen, (unsigned)sizeof(g_execEvidence));

    // Both gates use this kind predicate. The table checks the exported function
    // against the engine participant types, empty/closed values and invalid shapes.
    {
        struct KindCase { int kind; unsigned wantLocal; const char* why; };
        static const KindCase kKindCases[] = {
            { 0, 1u, "local human: the host row" },
            { 1, 1u, "LOCAL SPARE: THE COMPANIONS' OWN SHAPE (the kind-2 arm writes playerType 1/4)" },
            { 2, 0u, "local AI: REFUSED (no built-for row carries it)" },
            { 3, 0u, "REMOTE human: a real player in a tracked slot" },
            { 4, 0u, "REMOTE spare" },
            { 5, 0u, "REMOTE AI" },
            { 6, 0u, "outside the accepted set" },
            { 7, 0u, "the engine's EMPTY slot" },
            { 8, 0u, "the engine's CLOSED slot" },
            { -1, 0u, "no participant" },
            { 9, 0u, "outside the accepted set" }
        };
        const unsigned n = sizeof(kKindCases) / sizeof(kKindCases[0]);
        for (unsigned i = 0; i < n; ++i) {
            const unsigned got = LpParticipantIsLocalKind((unsigned)kKindCases[i].kind);
            Ev("kind %d -> local=%u (want %u) (%s)", kKindCases[i].kind, got,
               kKindCases[i].wantLocal, kKindCases[i].why);
            if (got != kKindCases[i].wantLocal) { *detail = 7000u + i; return 1; }
        }
        // ... and the constant the rule is built from is pinned, so a drift in it is a failed build
        // rather than a silently different policy.
        if (kKindLocalParticipantMax != 1u) { *detail = 7100u; return 1; }
    }

    // THE SYNTHETIC ENGINE: the form (whose +0x174 is the GameInfo), the GameInfo and its slot array,
    // with the engine's own offsets and its own 0xA8 stride.

    static unsigned char arena[0x2000];
    for (unsigned i = 0; i < sizeof(arena); ++i) arena[i] = 0;
    unsigned char* form  = arena;
    unsigned char* gi    = arena + 0x100;
    unsigned char* slots = arena + 0x800;
    *(volatile unsigned*)(form + kFormGameInfoField) = (unsigned)(ULONG_PTR)gi;
    *(volatile unsigned*)(gi + kGiSlotArray) = (unsigned)(ULONG_PTR)slots;
    *(volatile unsigned*)(gi + kGiSlotCount) = 2u;   // the mirrored arm is off -> row == index
    *(volatile unsigned*)(gi + kGiMirrorField) = 0u;

    // ---- (b) THE STUB'S BYTES, DECODED AT THE ADDRESS IT IS BUILT FOR ------------------
    {
        unsigned char stub[kStubLen];
        BuildStub(stub, kStubEntryVa, kTrackedMaskDefault);
        const StubDecode d = DecodeStub(stub, kStubEntryVa);
        if (!d.ok) { *detail = 100u + d.stopAt; return 1; }
        if (d.jumpTarget != kResumeVa) { *detail = 201u; return 1; }
        if (d.gateTarget != (unsigned)(ULONG_PTR)&LpHitGate) { *detail = 202u; return 1; }
        if (d.giArgSel != 0x0C) { *detail = 203u; return 1; }
        // ... and the TWO data fields are LOAD-BEARING, not decoration: a different origin address
        // produces a stub whose BOTH rel32 fields follow, so a hard-coded constant in either position
        // would be caught here.
        {
            unsigned char moved[kStubLen];
            BuildStub(moved, 0x70000000u, kTrackedMaskDefault);
            const StubDecode dmo = DecodeStub(moved, 0x70000000u);
            if (!dmo.ok || dmo.jumpTarget != kResumeVa) { *detail = 301u; return 1; }
            if (dmo.gateTarget != (unsigned)(ULONG_PTR)&LpHitGate) { *detail = 302u; return 1; }
            bool same = true;
            for (unsigned i = 0; i < kStubLen; ++i) if (moved[i] != stub[i]) { same = false; break; }
            if (same) { *detail = 303u; return 1; }
            // ... and the wrapped-address case still resolves
            unsigned char wrap[kStubLen];
            BuildStub(wrap, 0xFF000000u, kTrackedMaskDefault);
            const StubDecode dw = DecodeStub(wrap, 0xFF000000u);
            if (!dw.ok || dw.jumpTarget != kResumeVa) { *detail = 304u; return 1; }
            if (dw.gateTarget != (unsigned)(ULONG_PTR)&LpHitGate) { *detail = 305u; return 1; }
        }
    }
    // ---- (a) THE GATE, THE SUBSTITUTION AND THE SKIP, ON EVERY CASE -------------------
    //
    // THE ORDER MATTERS AND IT IS THE POINT OF THE REVISION: a GOOD GameInfo substitutes and is
    // counted; an UNUSABLE one WITHHOLDS the substitution (a named skip, counted), and the synthetic
    // engine's own bytes are proved UNCHANGED - which is what "fail-closed" means for this half of the
    // guard. Nothing in this block writes a game value: the gate cannot.
    {
        unsigned hitsBefore = g_hits;
        unsigned subsBefore = g_substitutions;
        const unsigned skipsBefore = g_skips;
        const unsigned maskSaved = g_trackedMask;
        const bool installedSaved = g_installed;
        const bool builtSaved = g_subLineBuilt;
        const bool logSaved = g_logEnabled;
        const bool skipLoggedSaved = g_skipLogged;
        const unsigned skipLogsSaved = g_skipLogs;
        char skipWhySaved[64];
        lstrcpynA(skipWhySaved, g_skipWhy, sizeof(skipWhySaved));
        // G8's own state: the driven cases move these counters, so they are saved
        // and restored exactly like the skip pair above.
        const unsigned kindRefusalsSaved = g_kindRefusals;
        const unsigned kindLogsSaved = g_kindLogs;
        const bool kindLoggedSaved = g_kindLogged;
        char kindWhySaved[64];
        lstrcpynA(kindWhySaved, g_kindWhy, sizeof(kindWhySaved));
        const unsigned nameKindRefusalsSaved = g_nameKindRefusals;
        const unsigned giSaved = g_giVa;
        const unsigned formSaved = g_formVa;
        const unsigned slotSaved = g_slotVa;
        const unsigned pageSaved = g_stubPage;
        char lineSaved[kSubLinesMax][kSubLineCap];
        for (unsigned i = 0; i < kSubLinesMax; ++i)
            for (unsigned k = 0; k < kSubLineCap; ++k) lineSaved[i][k] = g_subLines[i][k];

        g_trackedMask = kTrackedMaskDefault;
        g_installed = true;
        g_stubPage = kStubEntryVa;
        g_logEnabled = false;   // the hook's own file write is exercised by the live case, not here
        g_subLineBuilt = true;  // the renderer arms at install; the lines render at the first hit

        int rc = 0;
        const unsigned formVa = (unsigned)(ULONG_PTR)form;
        const unsigned giVa   = (unsigned)(ULONG_PTR)gi;
        // The first kind refusal supplies the recorded reason; later refusals only
        // increment the counter, so retain the expectation across the case loop.
        bool kindFirstRefusalSeen = false;
        // Record the current case separately so a full evidence buffer cannot hide
        // which input was being checked.
        g_kindTrace[0] = '\0';

        for (unsigned c = 0; c < kExecCaseCount && rc == 0; ++c) {
            unsigned char* slot = slots + kExecCases[c].slot * kSlotStride;
            *(volatile unsigned*)(slot + kSlotType)  = (unsigned)kExecCases[c].type;
            *(volatile unsigned*)(slot + kSlotIndex) = kExecCases[c].index;
            g_subLinesReady[kExecCases[c].index] = false;   // rendered at THIS hit, not earlier
            const unsigned wantRow = kExecCases[c].index;   // the mirrored arm is off in the arena
            const unsigned kindBefore = g_kindRefusals;
            // THE OBSERVED MASK IS *CUMULATIVE* - it accumulates over the whole run - so the per-case
            // property has to be a DELTA. Reading the mask directly made the case table order-dependent:
            // a refused row whose index an EARLIER accepted row had already substituted failed the
            // "this index was never substituted" assertion even though the refusal was correct
            // (measured while this guard was written: `detail 2810`, with `observedMask=0x00000006`
            // from the two accepted rows above it).
            const unsigned observedBefore = g_observedMask;
            wsprintfA(g_kindTrace,
                      "case=%u type=%d wantKind=%u wantHit=%u kindRefusals=%u kindWhy=%s first=%u "
                      "detail=%u",
                      c, kExecCases[c].type, kExecCases[c].wantKind, kExecCases[c].wantHit,
                      g_kindRefusals, g_kindWhy, kindFirstRefusalSeen ? 1u : 0u, *detail);

            // (i) THE GATE'S VERDICT, driven on the real function with the REAL GameInfo
            const unsigned verdict = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, giVa);

            // (ii) WHAT THE STUB LEAVES IN EAX - the decoded tail's own semantics (anchored to the
            // emitted bytes) with the verdict the gate just returned
            unsigned char stubBytes[kStubLen];
            BuildStub(stubBytes, kStubEntryVa, kTrackedMaskDefault);
            int sawType = 0;
            const unsigned outEax =
                StubEffectFromBytes(stubBytes, kStubEntryVa, slots, kExecCases[c].slot, verdict, &sawType);
            if (sawType != kExecCases[c].type) { *detail = 1000u + c; rc = 1; break; }
            if (outEax != kExecCases[c].wantEax) { *detail = 1100u + c; rc = 1; break; }
            if (verdict != kExecCases[c].wantHit) { *detail = 1200u + c; rc = 1; break; }

            if (kExecCases[c].wantHit) {
                if (g_hits != hitsBefore + 1u) { *detail = 2000u + c; rc = 1; break; }
                if (g_substitutions != subsBefore + 1u) { *detail = 2100u + c; rc = 1; break; }
                if (g_skips != skipsBefore) { *detail = 2150u + c; rc = 1; break; }
                char want[96];
                wsprintfA(want, "slot=%u type=%d row_index=%u", kExecCases[c].index, kExecCases[c].type, wantRow);
                if (!strstr(g_subLines[kExecCases[c].index], want)) { *detail = 2200u + c; rc = 1; break; }
                if (!strstr(g_subLines[kExecCases[c].index], "substituted=0")) { *detail = 2300u + c; rc = 1; break; }
                char wantGi[64];
                wsprintfA(wantGi, "gameinfo=0x%08X", giVa);
                if (!strstr(g_subLines[kExecCases[c].index], wantGi)) { *detail = 2400u + c; rc = 1; break; }
                // the form's own +0x174 field HELD the frame's GameInfo, so the measurement is `1`
                if (!strstr(g_subLines[kExecCases[c].index], "form_gi=1")) { *detail = 2500u + c; rc = 1; break; }
                hitsBefore = g_hits;
                subsBefore = g_substitutions;
            } else {
                // A SLOT THAT IS NOT CONFIGURED IS NEVER TOUCHED: the gate refuses it before it looks
                // at the GameInfo at all, so there is no substitution, no skip and no line.
                if (g_subLinesReady[kExecCases[c].index]) { *detail = 2600u + c; rc = 1; break; }
                if (g_hits != hitsBefore + 1u) { *detail = 2700u + c; rc = 1; break; }
                // ... and THIS hit added nothing to the observed mask (its own delta, not the total).
                if (g_observedMask != observedBefore) { *detail = 2800u + c; rc = 1; break; }
                hitsBefore = g_hits;
            }

            // (iii) *** G8, THE REFUSING DIRECTION, DRIVEN AND READ BACK FROM THE MODULE ***
            // THE WHOLE POINT OF THIS COLUMN. For a configured index whose participant is not
            // local-owned the gate must have REFUSED - and the proof is the module's OWN counter and
            // its OWN named reason, not this test's expectation:
            //   * `kind_refused` moved by exactly one for a refused row and by ZERO for every other
            //     row (so the refusal cannot be a blanket refusal of everything, and cannot leak into
            //     an accepted row);
            //   * `kind_why` carries the named direction (`participant_not_local` for site 1's live
            //     slot) - a refusal that was not NAMED would be invisible in the log;
            //   * a refused row renders NO substitution line and never enters the observed mask.
            // A kind refusal is NOT a GameInfo skip, so `g_skips` must not move for it either: the two
            // sentences stay distinguishable in the OBSERVED line.
            if (rc == 0) {
                const unsigned kindDelta = g_kindRefusals - kindBefore;
                if (kExecCases[c].wantKind) {
                    if (kindDelta != 1u) { *detail = 2850u + c; rc = 1; break; }
                    // THE MODULE RECORDS THE FIRST REFUSAL'S REASON AND COUNTS THE REST (the same
                    // bounded-logging rule the two skip reporters follow), so the EXPECTATION follows
                    // that rule: the FIRST refused row's reason must name ITS OWN kind
                    // (`participant_not_local_3`), and every later refused row must leave that recorded
                    // string EXACTLY as it was - the row's own kind moves the counter and the log line
                    // it renders, never the recorded reason. Both halves are asserted. (Three earlier
                    // versions of this expectation were wrong and every one of them was caught by the
                    // build: expecting each row's own kind in the reason (`detail 2862`), tracking the
                    // "first row seen" flag in a variable declared INSIDE the case loop so it reset
                    // every iteration (`detail 2871`), and giving a refused row an index the mask does
                    // not name - which measures the mask, not this guard (`detail 2862` again, with
                    // `kindRefusals` visibly unmoved in `LpExecDebug`).)
                    if (!kindFirstRefusalSeen) {
                        char wantWhy[64];
                        wsprintfA(wantWhy, "participant_not_local_%d", kExecCases[c].type);
                        if (lstrcmpA(g_kindWhy, wantWhy) != 0) { *detail = 2860u + c; rc = 1; break; }
                        kindFirstRefusalSeen = true;
                    } else if (lstrcmpA(g_kindWhy, "participant_not_local_3") != 0) {
                        *detail = 2870u + c; rc = 1; break;
                    }
                    Ev("kind refusal: slot=%u index=%u type=%d verdict=%u eax=%u refused=%u why=%s "
                       "(the mask named the index and the KIND still refused: nothing written, the "
                       "engine's own path taken)",
                       kExecCases[c].slot, kExecCases[c].index, kExecCases[c].type, verdict, outEax,
                       g_kindRefusals, g_kindWhy);
                } else if (kExecCases[c].wantHit) {
                    // AN ACCEPTED ROW MUST NOT TOUCH THE KIND COUNTER: this is what proves the guard
                    // is a KIND test and not a blanket refusal that happens to leave EAX alone.
                    if (kindDelta != 0u) { *detail = 2880u + c; rc = 1; break; }
                }
                // (a case with neither flag - an UNCONFIGURED index - is refused by the mask before
                //  the kind is ever read, so its delta is 0 for the same reason site 1's `type=4`
                // mission-NPC rows are: the gate answered at the index test and never looked further.)
            }
            Ev("case slot=%u index=%u type=%d verdict=%u eax=%u substituted=%u",
               kExecCases[c].slot, kExecCases[c].index, kExecCases[c].type, verdict, outEax,
               kExecCases[c].wantHit ? 1u : 0u);
        }

        // (iii) *** THE FAIL-CLOSED PROOF FOR THE RUNTIME GUARD ***
        // A TRACKED slot whose GameInfo the hook's frame carries is UNUSABLE must produce a SKIP:
        // verdict 0, no substitution, the synthetic engine BYTE-IDENTICAL, and the reason NAMED - and
        // then a GOOD GameInfo must still substitute, so the skip is not sticky.
        //
        // Test absent GameInfo as a fail-closed shape:
        //   (b) A GAMEINFO WHOSE PAGE IS NOT COMMITTED (`slot_count_unreadable`) - the page guard
        //       refuses it, so the module measures a missing page instead of faulting on it. The page
        //       is one this test allocates and then RELEASES, so "not committed" is a fact of this
        //       process rather than an assumption about address 0;
        //   (c) A GAMEINFO THAT EXISTS BUT HAS NO SLOTS (`slot_count_out_of_range`) - a session that is
        //       not ready yet.
        if (rc == 0) {
            unsigned char* slot = slots + 1u * kSlotStride;
            *(volatile unsigned*)(slot + kSlotType)  = 1u;
            *(volatile unsigned*)(slot + kSlotIndex) = 1u;
            g_subLinesReady[1] = false;
            const unsigned subsAtSkip = g_substitutions;
            const unsigned skipsAtSkip = g_skips;
            const unsigned hitsAtSkip = g_hits;

            // THE SNAPSHOT: every byte of the synthetic engine, taken the moment before the skips.
            unsigned char before[0x2000];
            for (unsigned i = 0; i < sizeof(before); ++i) before[i] = arena[i];

            // (a) NO GAMEINFO IN THE FRAME (the injection-time state)
            g_skipLogged = false;
            g_skipLogs = 0;
            g_skipWhy[0] = '\0';
            const unsigned v1 = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, 0u);
            if (v1 != 0u) { *detail = 5000u; rc = 1; }
            else if (g_substitutions != subsAtSkip) { *detail = 5001u; rc = 1; }
            else if (g_skips != skipsAtSkip + 1u) { *detail = 5002u; rc = 1; }
            else if (lstrcmpA(g_skipWhy, "hook_gameinfo_absent") != 0) { *detail = 5003u; rc = 1; }
            else if (!g_skipLogged) { *detail = 5004u; rc = 1; }
            else if (g_skipLogs != 1u) { *detail = 5005u; rc = 1; }
            else if (g_hits != hitsAtSkip + 1u) { *detail = 5006u; rc = 1; }
            // ... and the SECOND withheld substitution is COUNTED but NOT re-logged: the SKIP line is
            // written ONCE per run (the hook path is per-slot; a line per hit would flood the file).
            else {
                const unsigned v2 = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, 0u);
                if (v2 != 0u) { *detail = 5007u; rc = 1; }
                else if (g_skips != skipsAtSkip + 2u) { *detail = 5008u; rc = 1; }
                else if (g_skipLogs != 1u) { *detail = 5009u; rc = 1; }
                else if (!g_skipLogged) { *detail = 5010u; rc = 1; }
                else {
                    Ev("skip why=hook_gameinfo_absent (2nd hit) verdict=0 skipped=%u (was %u) "
                       "skip_lines_written=%u (logged ONCE, still counted)", g_skips, skipsAtSkip, g_skipLogs);
                }
            }
            // An uncommitted GameInfo page must be refused by the page guard without
            // dereferencing it; the fixture owns a reserved but uncommitted region.
            if (rc == 0) {
                void* reserved = VirtualAlloc(0, 4096, MEM_RESERVE, PAGE_NOACCESS);
                if (!reserved) { *detail = 5100u; rc = 1; }
                else {
                    const unsigned reservedVa = (unsigned)(ULONG_PTR)reserved;
                    g_skipLogged = false;
                    g_skipWhy[0] = '\0';
                    const unsigned v3 = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, reservedVa);
                    if (v3 != 0u) { *detail = 5101u; rc = 1; }
                    else if (g_substitutions != subsAtSkip) { *detail = 5102u; rc = 1; }
                    else if (g_skips != skipsAtSkip + 3u) { *detail = 5103u; rc = 1; }
                    else if (lstrcmpA(g_skipWhy, "slot_count_unreadable") != 0) { *detail = 5104u; rc = 1; }
                    else if (!g_skipLogged) { *detail = 5105u; rc = 1; }
                    else if (g_skipLogs != 2u) { *detail = 5106u; rc = 1; }
                    VirtualFree(reserved, 0, MEM_RELEASE);
                }
            }
            // (c) A GAMEINFO THAT IS READABLE BUT HAS NO SLOTS: the same arena, zeroed, with only the
            //     count field present and 0 - i.e. a session object that is not ready.
            if (rc == 0) {
                static unsigned char emptyGi[0x1000];
                for (unsigned i = 0; i < sizeof(emptyGi); ++i) emptyGi[i] = 0;
                g_skipLogged = false;
                g_skipWhy[0] = '\0';
                const unsigned v4 = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, (unsigned)(ULONG_PTR)emptyGi);
                if (v4 != 0u) { *detail = 5200u; rc = 1; }
                else if (g_substitutions != subsAtSkip) { *detail = 5201u; rc = 1; }
                else if (g_skips != skipsAtSkip + 4u) { *detail = 5202u; rc = 1; }
                else if (lstrcmpA(g_skipWhy, "slot_count_out_of_range") != 0) { *detail = 5203u; rc = 1; }
                else if (!g_skipLogged) { *detail = 5204u; rc = 1; }
                else if (g_skipLogs != 3u) { *detail = 5205u; rc = 1; }
            }
            // (d) THE ENGINE'S OWN BYTES ARE UNCHANGED BY EVERY ONE OF THOSE SKIPS - measured, and
            //     written into the evidence with the substitution counter, so the printed proof is the
            //     pair "verdict 0 AND substitutions unchanged AND the engine's bytes identical".
            const bool arenaOk = ArenaSame(arena, before, (unsigned)sizeof(before));
            if (rc == 0 && !arenaOk) {
                for (unsigned i = 0; i < sizeof(before); ++i) {
                    if (arena[i] != before[i]) { *detail = 5300u + i; rc = 1; break; }
                }
            }
            if (rc == 0) {
                const unsigned subsNow = g_substitutions;
                Ev("skip why=hook_gameinfo_absent verdict=0 substitutions=%u (was %u) writes=0 arena=%s",
                   subsNow, subsAtSkip, arenaOk ? "unchanged" : "CHANGED");
                Ev("skip why=slot_count_unreadable verdict=0 substitutions=%u (was %u) writes=0 arena=%s",
                   subsNow, subsAtSkip, arenaOk ? "unchanged" : "CHANGED");
                Ev("skip why=slot_count_out_of_range verdict=0 substitutions=%u (was %u) writes=0 arena=%s",
                   subsNow, subsAtSkip, arenaOk ? "unchanged" : "CHANGED");
                Ev("skips so far=%u skip_lines_written=%u arena=%s (nothing was written on any path)",
                   g_skips, g_skipLogs, arenaOk ? "unchanged" : "CHANGED");
            }
            // (e) ... AND A GOOD GAMEINFO STILL SUBSTITUTES AFTER ALL OF THAT (the skip is not sticky).
            if (rc == 0) {
                g_skipLogged = false;
                g_skipWhy[0] = '\0';
                const unsigned v5 = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, giVa);
                if (v5 != 1u) { *detail = 5400u; rc = 1; }
                else if (g_substitutions != subsAtSkip + 1u) { *detail = 5401u; rc = 1; }
                else if (g_skips != skipsAtSkip + 4u) { *detail = 5402u; rc = 1; }
                else if (!strstr(g_subLines[1], "slot=1") || !strstr(g_subLines[1], "substituted=0")) {
                    *detail = 5403u; rc = 1;
                }
                else {
                    Ev("good gameinfo: verdict=1 substitutions=%u (was %u) arena=%s",
                       g_substitutions, subsAtSkip, ArenaSame(arena, before, (unsigned)sizeof(before))
                                                            ? "unchanged" : "CHANGED");
                    Ev("good gameinfo line: %s", g_subLines[1]);
                }
            }
        }

        // THE SUBSTITUTION IS SLOT-ADDRESSED: exactly the configured slots were substituted.
        if (rc == 0 && (g_observedMask & kTrackedMaskDefault) != kTrackedMaskDefault) { *detail = 3000u; rc = 1; }

        // ... and with `slots=0` (a mask naming only slot 0), slot 1's type-1 stays UNCHANGED - the
        // five mission-NPC slots are the same case, and one of them is in the table above.
        if (rc == 0) {
            g_trackedMask = 1u;
            unsigned char* slot = slots + 1u * kSlotStride;
            *(volatile unsigned*)(slot + kSlotType)  = 1u;
            *(volatile unsigned*)(slot + kSlotIndex) = 1u;
            const unsigned v = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, giVa);
            int sawType = 0;
            const unsigned outEax = StubEffect(slots, 1u, v, &sawType);
            if (v != 0u || outEax != 1u || sawType != 1) { *detail = 3100u; rc = 1; }
            // ... and a HOST slot (index 0) with the default mask keeps its type too: sub-slot 0 is
            // the human, and it is NOT in `slots=1,2`.
            g_trackedMask = kTrackedMaskDefault;
            slot = slots + 0u * kSlotStride;
            *(volatile unsigned*)(slot + kSlotType)  = 0u;
            *(volatile unsigned*)(slot + kSlotIndex) = 0u;
            const unsigned v0 = LpHitGate((unsigned)(ULONG_PTR)slot, formVa, giVa);
            if (v0 != 0u || StubEffect(slots, 0u, v0, &sawType) != 0u) { *detail = 3102u; rc = 1; }
        }

        // (iii) THE ROW THE MAPPER WILL PICK, both arms - the engine's own function, modelled
        if (rc == 0) {
            const unsigned giVa2 = (unsigned)(ULONG_PTR)gi;
            *(volatile unsigned*)(gi) = 0u;
            *(volatile unsigned*)(gi + kGiMirrorField) = 0u;
            for (unsigned s = 0; s <= kSlotIndexMax; ++s) {
                if (RowIndexForSlot(giVa2, s) != s) { *detail = 4000u + s; rc = 1; break; }
            }
            if (rc == 0) {
                *(volatile unsigned*)(gi + kGiMirrorField) = 1u;
                for (unsigned s = 0; s <= kSlotIndexMax; ++s) {
                    if (RowIndexForSlot(giVa2, s) != (((7u - s) / 2u) + s)) { *detail = 4100u + s; rc = 1; break; }
                }
                *(volatile unsigned*)(gi) = 0x60u;
                if (rc == 0 && RowIndexForSlot(giVa2, 1u) != 1u) { *detail = 4200u; rc = 1; }
                *(volatile unsigned*)(gi) = 0u;
                *(volatile unsigned*)(gi + kGiMirrorField) = 0u;
            }
        }

        // (iv) *** SITES 2 AND 3: BOTH GATES, BOTH DIRECTIONS, ON A SYNTHETIC ENGINE ***
        // The NAME gate is driven through a synthetic by-value slot copy addressed the way the hook
        // addresses it (frame = copy - 8, so `frame+0xA0` IS `copy+0x98`), and the BAR gate through a
        // synthetic form whose eight rows start at `form+0x6C`. Every case is either OURS (verdict 1)
        // or the engine's own path (verdict 0) - and the withheld ones are NAMED. The two gates write
        // nothing, which is proved by snapshotting the region they read and comparing it afterwards.
        if (rc == 0) {
            const unsigned nHits0 = g_nameHits, nOurs0 = g_nameOurs, nVan0 = g_nameVanilla;
            const unsigned nWith0 = g_nameWithheld, nSkipLogs0 = g_nameSkipLogs;
            const unsigned nVanLog0 = g_nameVanillaLogged, nObs0 = g_nameObservedMask;
            // G8's own state, saved and restored with everything else: these cases DRIVE the counter,
            // so the test's own arithmetic is about a counter it set back to a known value.
            const unsigned nKindR0 = g_nameKindRefusals, nKindL0 = g_nameKindLogs;
            const bool nKindLog0 = g_nameKindLogged;
            char nKindWhy0[64];
            lstrcpynA(nKindWhy0, g_nameKindWhy, sizeof(nKindWhy0));
            const bool nSkipLog0 = g_nameSkipLogged, nBuilt0 = g_nameLineBuilt;
            char nWhy0[64];
            lstrcpynA(nWhy0, g_nameSkipWhy, sizeof(nWhy0));

            unsigned char* copy   = arena + 0x1000;   // the synthetic 0xA8-byte slot copy
            unsigned char* text   = arena + 0x1200;   // the wide name the copy's +0x04 points at
            for (unsigned i = 0; i < 0x100u; ++i) copy[i] = 0;
            for (unsigned i = 0; i < 0x40u; ++i) text[i] = 0;
            {
                const char* nm = "AI Companion 1";
                for (unsigned i = 0; i < 14u; ++i) ((unsigned short*)text)[i] = (unsigned short)nm[i];
            }
            const unsigned copyVa  = (unsigned)(ULONG_PTR)copy;
            const unsigned frameVa2 = copyVa - kSlotCopyBase;        // frame + 8 == the copy base
            const unsigned textVa  = (unsigned)(ULONG_PTR)text;
            unsigned char* const reg = arena + 0x1000;   // everything the gate may read
            const unsigned regLen = 0x800u;
            bool gatesWrote = false;

            g_nameLineBuilt = true;
            *(volatile unsigned*)(copy + kSlotIndex) = 1u;
            *(volatile unsigned*)(copy + 4u) = textVa;
            // G8: the copy's PARTICIPANT KIND at `+0x00` = `[ebp+0x08]`, the field the engine's own
            // copy ctor fills first and the formatter itself dispatches on. `1` is the LOCAL spare /
            // companion shape, i.e. the row this module was built for.
            *(volatile unsigned*)(copy + kSlotType) = 1u;
            g_nameLinesReady[1] = false;

            // (a) NAME, OURS: the copy's index 1 with a readable name -> ARM A, ONE rendered line
            const unsigned nv1 = ProbeNameGate(frameVa2, reg, regLen, &gatesWrote);
            if (nv1 != 1u) { *detail = 6000u; rc = 1; }
            else if (g_nameOurs != nOurs0 + 1u) { *detail = 6001u; rc = 1; }
            else if (!strstr(g_nameLines[1], "slot=1") || !strstr(g_nameLines[1], "arm=ours") ||
                     !strstr(g_nameLines[1], "text=\"AI Companion 1\"")) { *detail = 6002u; rc = 1; }
            else {
                Ev("name gate ours: verdict=1 line=%s", g_nameLines[1]);
            }
            // (b) NAME, NOT OURS: index 3 is a mission NPC -> the engine's own ARM B, counted only
            if (rc == 0) {
                *(volatile unsigned*)(copy + kSlotIndex) = 3u;
                const unsigned v = ProbeNameGate(frameVa2, reg, regLen, &gatesWrote);
                if (v != 0u) { *detail = 6010u; rc = 1; }
                else if (g_nameVanilla != nVan0 + 1u) { *detail = 6011u; rc = 1; }
                else if (g_nameLinesReady[3]) { *detail = 6012u; rc = 1; }
                else if (g_nameObservedMask & (1u << 3)) { *detail = 6013u; rc = 1; }
                else {
                    Ev("name gate not ours: verdict=0 slot=3 vanilla=%u arm=vanilla (the engine's own "
                       "ARM B is replayed byte for byte)", g_nameVanilla);
                }
            }
            // (c) NAME, OURS BUT UNUSABLE: the copy's name pointer is absent -> ARM A WITHHELD, named
            if (rc == 0) {
                *(volatile unsigned*)(copy + kSlotIndex) = 1u;
                *(volatile unsigned*)(copy + 4u) = 0u;
                g_nameSkipLogged = false;
                g_nameSkipWhy[0] = '\0';
                const unsigned v = ProbeNameGate(frameVa2, reg, regLen, &gatesWrote);
                if (v != 0u) { *detail = 6020u; rc = 1; }
                else if (g_nameWithheld != nWith0 + 1u) { *detail = 6021u; rc = 1; }
                else if (lstrcmpA(g_nameSkipWhy, "slot_name_unreadable") != 0) { *detail = 6022u; rc = 1; }
                else {
                    Ev("name gate withheld: verdict=0 why=%s writes=0 (ARM A withheld, the engine's own "
                       "ARM B replayed)", g_nameSkipWhy);
                }
            }
            // (c2) *** G8'S REFUSING DIRECTION AT SITE 2 *** - THE CASE THE GUARD EXISTS FOR.
            // The copy's INDEX is one the configured mask names (1) and its NAME pointer is perfectly
            // readable, so before G8 this row would have taken ARM A and been renamed with the MOD's
            // own text. Its PARTICIPANT KIND is 3 = a REMOTE HUMAN (family 0 + the owner bits; in a
            // matchmade session that is the peer sitting in this party slot), so the gate must REFUSE:
            // verdict 0, ARM A withheld, the engine's own ARM B replayed - and the refusal must be
            // NAMED (`copy_participant_not_local`) and COUNTED, from the module's own state.
            if (rc == 0) {
                const unsigned nKind0 = g_nameKindRefusals;
                const unsigned nObs0b = g_nameObservedMask;
                const unsigned nWith0b = g_nameWithheld;
                *(volatile unsigned*)(copy + kSlotIndex) = 1u;
                *(volatile unsigned*)(copy + 4u) = textVa;
                *(volatile unsigned*)(copy + kSlotType) = 3u;   // REMOTE-OWNED
                g_nameKindLogged = false;
                g_nameKindWhy[0] = '\0';
                const unsigned v = ProbeNameGate(frameVa2, reg, regLen, &gatesWrote);
                if (v != 0u) { *detail = 6050u; rc = 1; }
                else if (g_nameKindRefusals != nKind0 + 1u) { *detail = 6051u; rc = 1; }
                else if (lstrcmpA(g_nameKindWhy, "copy_participant_not_local_3") != 0) { *detail = 6052u; rc = 1; }
                // THE REFUSAL TOOK NO ARM-A PATH, and both are DELTAS: case (a) above already named
                // index 1, so `g_nameOurs`/`g_nameObservedMask` are cumulative (this is the same
                // order-dependence the case loop's `observedBefore` fixes - and it was measured here
                // with `detail 6054` before the comparison became a delta).
                else if (g_nameOurs != nOurs0 + 1u) { *detail = 6053u; rc = 1; }
                else if (g_nameObservedMask != nObs0b) { *detail = 6054u; rc = 1; }
                else if (g_nameWithheld != nWith0b) { *detail = 6055u; rc = 1; }  // not a name skip
                else {
                    Ev("name gate REFUSED by kind: verdict=0 kind=3 why=%s refused=%u "
                       "(the mask named the index and the KIND refused: ARM A withheld, the engine's "
                       "own ARM B replayed, nothing written)", g_nameKindWhy, g_nameKindRefusals);
                }
            }
            // (c3) ... and the SAME refusal for a remote AI (kind 5) - the allow-list is over the LOCAL
            // shape, not over one remote value, so every owner-flagged value takes the same named path.
            if (rc == 0) {
                const unsigned nKind1 = g_nameKindRefusals;
                *(volatile unsigned*)(copy + kSlotType) = 5u;   // family 2 (AI) + REMOTE
                g_nameKindLogged = false;
                g_nameKindWhy[0] = '\0';
                const unsigned v = ProbeNameGate(frameVa2, reg, regLen, &gatesWrote);
                if (v != 0u) { *detail = 6060u; rc = 1; }
                else if (g_nameKindRefusals != nKind1 + 1u) { *detail = 6061u; rc = 1; }
                // THE REASON NAMES THE KIND REFUSED AT THIS SITE - and it does say 5 here, because the
                // module's "record the FIRST refusal only" rule is per reporter and THIS test clears
                // `g_nameKindWhy` before the call (as case (c) above clears the name-skip reason), so
                // the recorded string is this row's own.
                else if (lstrcmpA(g_nameKindWhy, "copy_participant_not_local_5") != 0) { *detail = 6062u; rc = 1; }
                else {
                    Ev("name gate REFUSED by kind: verdict=0 kind=5 why=%s refused=%u",
                       g_nameKindWhy, g_nameKindRefusals);
                }
            }
            // (d) NAME, AN UNCOMMITTED FRAME: the page guard refuses it - never a read, never a fault
            if (rc == 0) {
                void* reserved = VirtualAlloc(0, 4096, MEM_RESERVE, PAGE_NOACCESS);
                if (!reserved) { *detail = 6030u; rc = 1; }
                else {
                    g_nameSkipLogged = false;
                    g_nameSkipWhy[0] = '\0';
                    const unsigned v = ProbeNameGate((unsigned)(ULONG_PTR)reserved, reg, regLen, &gatesWrote);
                    VirtualFree(reserved, 0, MEM_RELEASE);
                    if (v != 0u) { *detail = 6031u; rc = 1; }
                    else if (lstrcmpA(g_nameSkipWhy, "slot_copy_unreadable") != 0) { *detail = 6032u; rc = 1; }
                    else {
                        Ev("name gate withheld: verdict=0 why=%s (a missing page is a measurement)",
                           g_nameSkipWhy);
                    }
                }
            }
            // (e) ... and a good copy still names afterwards: the withheld arm is not sticky
            if (rc == 0) {
                *(volatile unsigned*)(copy + kSlotIndex) = 1u;
                *(volatile unsigned*)(copy + 4u) = textVa;
                *(volatile unsigned*)(copy + kSlotType) = 1u;   // LOCAL again (G8)
                g_nameLinesReady[1] = false;
                if (ProbeNameGate(frameVa2, reg, regLen, &gatesWrote) != 1u) { *detail = 6040u; rc = 1; }
                else if (!strstr(g_nameLines[1], "text=\"AI Companion 1\"")) { *detail = 6041u; rc = 1; }
            }
            // (f) THE NAME GATE WROTE NOTHING: every byte of the region it read was compared
            //     immediately after each call above, and no call moved one of them
            if (rc == 0 && gatesWrote) { *detail = 6200u; rc = 1; }
            // ... and the KIND half of the same property: the counter the refusals moved is the
            // module's, and the accepted path still ran after two refusals (the row above).
            if (rc == 0 && g_nameKindRefusals != nKindR0 + 2u) { *detail = 6210u; rc = 1; }
            if (rc == 0) {
                Ev("site2 gate: writes=0 region=%u bytes name_ours=%u name_vanilla=%u name_withheld=%u",
                   regLen, g_nameOurs - nOurs0, g_nameVanilla - nVan0, g_nameWithheld - nWith0);
            }
            (void)nHits0; (void)nSkipLogs0; (void)nVanLog0; (void)nObs0; (void)nSkipLog0; (void)nBuilt0;
            g_nameHits = nHits0; g_nameOurs = nOurs0; g_nameVanilla = nVan0;
            g_nameWithheld = nWith0; g_nameSkipLogs = nSkipLogs0; g_nameVanillaLogged = nVanLog0;
            g_nameObservedMask = nObs0; g_nameSkipLogged = nSkipLog0; g_nameLineBuilt = nBuilt0;
            lstrcpynA(g_nameSkipWhy, nWhy0, sizeof(g_nameSkipWhy));
            // G8's own state, restored after the cases that drove it
            g_nameKindRefusals = nKindR0; g_nameKindLogs = nKindL0; g_nameKindLogged = nKindLog0;
            lstrcpynA(g_nameKindWhy, nKindWhy0, sizeof(g_nameKindWhy));
            for (unsigned i = 0; i < kNameLinesMax; ++i) g_nameLinesReady[i] = false;
        }

        // restore this module's state
        g_installed = installedSaved;
        g_subLineBuilt = builtSaved;
        g_logEnabled = logSaved;
        g_skipLogged = skipLoggedSaved;
        g_skipLogs = skipLogsSaved;
        lstrcpynA(g_skipWhy, skipWhySaved, sizeof(g_skipWhy));
        // G8's state, restored with everything else: the counters this test drove are the module's
        // OWN, so the restore must be as complete as the save above.
        g_kindRefusals = kindRefusalsSaved;
        g_nameKindRefusals = nameKindRefusalsSaved;
        g_kindLogs = kindLogsSaved;
        g_kindLogged = kindLoggedSaved;
        lstrcpynA(g_kindWhy, kindWhySaved, sizeof(g_kindWhy));
        for (unsigned i = 0; i < kSubLinesMax; ++i)
            for (unsigned k = 0; k < kSubLineCap; ++k) g_subLines[i][k] = lineSaved[i][k];
        g_trackedMask = maskSaved;
        g_giVa = giSaved;
        g_formVa = formSaved;
        g_slotVa = slotSaved;
        g_stubPage = pageSaved;
    }
    if (*detail == 0u && !ProductNameGateSelfTest(detail)) return 1;
    return (*detail == 0u) ? 0 : 1;
}

} // namespace lp

extern "C" __declspec(dllexport) int LpSelfTest(char* detail, unsigned cap) {
    return lp::SelfTest(detail, cap);
}
extern "C" __declspec(dllexport) int LpSlotListSelfTest(unsigned* detail, char* text, unsigned cap) {
    return lp::SlotListSelfTest(detail, text, cap);
}

extern "C" __declspec(dllexport) int LpStubExecSelfTest(unsigned* detail) {
    return lp::StubExecSelfTest(detail);
}
extern "C" __declspec(dllexport) int LpConfigSwitchSelfTest(unsigned* detail, char* text, unsigned cap) {
    return lp::ConfigSwitchSelfTest(detail, text, cap);
}
// Expose the runtime gate self-test's verdicts, counters and memory checks.
extern "C" __declspec(dllexport) const char* LpExecEvidence() { return lp::g_execEvidence; }
// THE FAILING CASE'S OWN VALUES, on a channel the evidence buffer's 4096-byte bound cannot truncate:
// `LpStubExecSelfTest`'s loop keeps the case it is about to judge here, and the self-test host prints
// it whenever that check fails.
extern "C" __declspec(dllexport) const char* LpExecDebug() { return lp::g_kindTrace; }
#endif

// ===========================================================================
// The unified runtime owns startup and safe shutdown. The standalone
// comparison DLL invokes the same install/uninstall functions on process
// attach/detach; Install performs its own identity and self-test checks.
#if defined(LSS_FINAL_STAND_RUNTIME)
namespace lss::dow2 {

bool StartLocalLoadingCompanionRows(ReadLocalLoadingParticipant read) {
    if (!read) return false;
    static SRWLOCK installLock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&installLock);
    if (!lp::g_readLocalLoadingParticipant) {
        // Install may leave reachable stubs even when it refuses a patch.
        lp::g_readLocalLoadingParticipant = read;
        lp::Install();
    }
    const bool ready = lp::g_readLocalLoadingParticipant == read && lp::g_installed;
    ReleaseSRWLockExclusive(&installLock);
    return ready;
}

} // namespace lss::dow2
#elif defined(LSS_UNIFIED_RUNTIME)
namespace lss { namespace runtime {
ComponentStatus StartLoadingCompanionRows(const RuntimeContext& context) {
    if (!context.runtime_module || !context.startup_settings)
        return {ComponentState::Failed, "loading_companion_rows_context_missing"};
    HMODULE self = 0;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCSTR)(void*)&StartLoadingCompanionRows, &self) || self != context.runtime_module)
        return {ComponentState::Failed, "loading_companion_rows_module_mismatch"};
    if (GetEnvironmentVariableA("LSS_LOADING_ROWS_SELFTEST", 0, 0) != 0)
        return {ComponentState::SelfTestOnly, "loading_companion_rows_selftest_only"};
    const bool installed = lp::Install();
    if (installed && lp::g_installed)
        return {ComponentState::Ready, "loading_companion_rows_ready"};
    if (installed && lp::g_disabled)
        return {ComponentState::Disabled, "loading_companion_rows_disabled"};
    return {ComponentState::Failed, "loading_companion_rows_install_refused"};
}
ComponentStatus StopLoadingCompanionRows() {
    if (lp::g_installed || lp::g_savedSiteBytesValid || lp::g_stubMem)
        return {ComponentState::Failed, "loading_companion_rows_quiescence_unproven"};
    return {ComponentState::Stopped, "loading_companion_rows_stopped"};
}
} } // namespace lss::runtime
#else
BOOL APIENTRY DllMain(HMODULE, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(0);
        lp::Install();
    } else if (reason == DLL_PROCESS_DETACH) {
        lp::Uninstall();
    }
    return TRUE;
}
#endif
