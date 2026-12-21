/* Scenario - the engine-convention thunks, and the synthetic writers the self-test executes.
 *
 * The two engine writers this module calls do NOT use the C calling convention:
 *
 *   FUN_00410078  (narrow / race name) : ECX = const char*    src, [esp+4] = dest object, `ret 4`
 *   FUN_00419E80  (wide   / player name): ESI = const wchar_t* src, [esp+4] = dest object, `ret 4`
 *
 * (Both conventions were read off the call sites the engine itself uses - 0x00446860 for the race
 * name inside the Last Stand slot builder, 0x0044CCAE for the wide name inside the vanilla default
 * filler - and both functions end in `ret 4`.)
 *
 * `scn_call_*` reproduce that entry state exactly, so the live path and the self-test run the SAME
 * code. `scn_fake_*` are the synthetic writers the executed self-test points those thunks at: they
 * implement the same convention and the same three-word string-object layout
 * ({start, finish, end_of_storage}) without any engine code, so the convention itself is proven on
 * the real CPU.
 *
 * `scn_exec_driver` reproduces the OTHER half of the hook's contract: the engine reaches the stub
 * with a `jmp` from the function entry, i.e. with `[esp]` = its own return address and `[esp+4]` =
 * the function's first argument (the GameInfo). The driver calls the stub with exactly that frame
 * and returns what the continuation left in EAX (the displaced `mov eax,0xF0EB7E`).
 *
 * `scn_mem_exec_driver` does the same for the member-count latch's site: a function TAIL, where the
 * second argument is still the out vector and the five stolen bytes end in `ret 8`.
 */

    .text

/* The descriptor-builder call-wrapper ABI probe. It enters the emitted page wrapper with the
 * builder's two register arguments (EAX=descriptor vector, ECX=records vector) plus the original
 * five stack arguments. It verifies that the wrapper returns with ESP exactly balanced. */
    .globl _scn_descriptor_exec_driver
_scn_descriptor_exec_driver:
    push %ebp
    mov  %esp, %ebp
    push %ebx
    push %esi
    push %edi
    sub  $8, %esp
    mov  %esp, -16(%ebp)          /* ESP immediately before the five native arguments */
    push 36(%ebp)                 /* arg5 */
    push 32(%ebp)                 /* arg4 */
    push 28(%ebp)                 /* arg3 */
    push 24(%ebp)                 /* arg2/flags */
    push 20(%ebp)                 /* arg1/records vector */
    mov  12(%ebp), %eax           /* hidden EAX = descriptor vector */
    mov  16(%ebp), %ecx           /* hidden ECX = records vector */
    call *8(%ebp)                 /* the emitted wrapper */
    mov  %eax, -20(%ebp)          /* preserve the native AL result */
    mov  40(%ebp), %ecx           /* optional stack-balanced out dword */
    test %ecx, %ecx
    jz   1f
    mov  %esp, %eax
    cmp  -16(%ebp), %eax
    sete %al
    movzbl %al, %eax
    mov  %eax, (%ecx)
1:
    mov  -20(%ebp), %eax
    lea  -12(%ebp), %esp
    pop  %edi
    pop  %esi
    pop  %ebx
    pop  %ebp
    ret

/* Native builder stand-in with the same custom register/stack ABI and `ret 0x14`. */
    .globl _scn_descriptor_fake_native
_scn_descriptor_fake_native:
    mov  %eax, _g_descriptorExecEax
    mov  %ecx, _g_descriptorExecEcx
    mov  4(%esp), %eax
    mov  %eax, _g_descriptorExecArgs+0
    mov  8(%esp), %eax
    mov  %eax, _g_descriptorExecArgs+4
    mov  12(%esp), %eax
    mov  %eax, _g_descriptorExecArgs+8
    mov  16(%esp), %eax
    mov  %eax, _g_descriptorExecArgs+12
    mov  20(%esp), %eax
    mov  %eax, _g_descriptorExecArgs+16
    mov  $0x13572401, %eax
    ret  $20

/* void scn_call_narrow(const char* src, void* dest, unsigned target) */
    .globl _scn_call_narrow
_scn_call_narrow:
    push %ebp
    mov  %esp, %ebp
    push %ebx
    push %esi
    push %edi
    mov  8(%ebp), %ecx            /* ECX = src  (the engine's own convention) */
    push 12(%ebp)                 /* the engine pushes the dest object      */
    call *16(%ebp)                /* ...and calls the writer                */
    pop  %edi
    pop  %esi
    pop  %ebx
    pop  %ebp
    ret

/* void scn_call_wide(const wchar_t* src, void* dest, unsigned target) */
    .globl _scn_call_wide
_scn_call_wide:
    push %ebp
    mov  %esp, %ebp
    push %ebx
    push %esi
    push %edi
    mov  8(%ebp), %esi            /* ESI = src (the engine's own convention) */
    push 12(%ebp)
    call *16(%ebp)
    pop  %edi
    pop  %esi
    pop  %ebx
    pop  %ebp
    ret

/* --- the synthetic writers (same convention, same layout, no engine code) ------------------- */

/* ECX = src (char*), [esp+4] = dest object */
    .globl _scn_fake_narrow_probe
_scn_fake_narrow_probe:
    mov  4(%esp), %eax
    mov  %ecx, (%eax)             /* start = src            */
    mov  %ecx, %edx
1:  cmpb $0, (%edx)
    je   2f
    inc  %edx
    jmp  1b
2:  mov  %edx, 4(%eax)            /* finish = src + len     */
    lea  1(%edx), %edx
    mov  %edx, 8(%eax)            /* end_of_storage         */
    incl _g_fakeNarrowCalls
    ret  $4

/* ESI = src (wchar_t*), [esp+4] = dest object */
    .globl _scn_fake_wide_probe
_scn_fake_wide_probe:
    mov  4(%esp), %eax
    mov  %esi, (%eax)
    mov  %esi, %edx
1:  cmpw $0, (%edx)
    je   2f
    add  $2, %edx
    jmp  1b
2:  mov  %edx, 4(%eax)
    add  $2, %edx
    mov  %edx, 8(%eax)
    incl _g_fakeWideCalls
    ret  $4

/* --- the executed-stub driver --------------------------------------------------------------- */

/* The continuation the executed stub jumps to. It stands exactly where 0x0041B39F stands in the
 * engine: the stub has already restored the registers, so all it must do is return EAX to the
 * driver, which is the top of the stack. */
    .globl _scn_exec_continue
_scn_exec_continue:
    pushfl
    pop  _g_syncExecFlags
    mov  %esp, _g_syncExecResumeEsp
    mov  %eax, _g_syncExecAnswer
    mov  %ebx, _g_syncExecEbx
    mov  %esi, _g_syncExecEsi
    mov  %edi, _g_syncExecEdi
    ret

/* int scn_exec_driver(void* stub, unsigned gi)
 *   builds the engine's own frame ([esp] = a return address, [esp+4] = gi), enters the stub the way
 *   the engine does, drops the argument the way the engine's epilogue does, and returns EAX. */
    .globl _scn_exec_driver
_scn_exec_driver:
    push %ebx
    push %esi
    push %edi
    mov  16(%esp), %eax           /* stub */
    mov  %eax, _g_syncExecStub
    mov  20(%esp), %edx           /* gi   */
    push %edx                     /* the engine's argument push */
    mov  %ebx, _g_syncExecEbxBefore
    mov  %esi, _g_syncExecEsiBefore
    mov  %edi, _g_syncExecEdiBefore
    pushfl
    pop  %eax
    orl  $0x246, %eax              /* known IF/PF/ZF pattern; the displaced MOV must preserve it */
    push %eax
    popfl
    pushfl
    pop  %eax
    mov  %eax, _g_syncExecFlagsBefore
    lea  -4(%esp), %eax            /* CALL adds its return word before the stub sees this frame */
    mov  %eax, _g_syncExecEntryEsp
    call *_g_syncExecStub          /* into the stub (the engine jmps; the frame is the same) */
    add  $4, %esp                 /* the engine's epilogue drops the argument */
    pop  %edi
    pop  %esi
    pop  %ebx
    ret

/* int scn_mem_exec_driver(void* stub, unsigned outVec)
 *   builds the frame the engine's member getter (0x005F6E60) has at the site this module latches
 *   (0x005F6EA6): [esp] = its saved EDI, [esp+4] = its saved ESI, [esp+8] = the return address it
 *   was called with, [esp+0xC] = its first argument, [esp+0x10] = its SECOND argument (the out
 *   vector). The stub must push that second argument and then replay `pop edi / pop esi / ret 8`,
 *   which lands back here with both arguments dropped. ESI afterwards carries the canary that stood
 *   in the saved-ESI slot, so the caller can prove the replayed `pop esi` consumed exactly that slot.
 *   Returns the canary in EAX. */
    .globl _scn_mem_exec_driver
_scn_mem_exec_driver:
    push %ebp
    mov  %esp, %ebp
    push %ebx
    push %esi
    push %edi
    mov  8(%ebp), %eax            /* stub */
    mov  12(%ebp), %ecx           /* the getter's arg2: the out vector */
    push %ecx                     /* arg2 (out)  - pushed FIRST, so it ends at [esp+0x10] */
    pushl $0x11111111             /* arg1 (this) */
    pushl $1f                     /* the return address the getter was called with */
    pushl $0x5F5F5F5F             /* saved ESI (canary) */
    pushl $0x5E5E5E5E             /* saved EDI (canary) - the site's own [esp] */
    jmp  *%eax                    /* into the stub, exactly as the `E9` at 0x005F6EA6 does */
1:  mov  %esi, %eax               /* the replayed `pop esi` must have loaded the ESI canary */
    pop  %edi
    pop  %esi
    pop  %ebx
    pop  %ebp
    ret

/* ============================ THE SITE-2 NAME STUB'S RESUME CONTRACT =============================
 *
 * At 0x007E7472 the replacement must leave its result in EAX for the
 * continuation at 0x007E7479. The Player remains in EBX and ESP must match
 * the native frame. The executed stub driver checks the resume contract:
 *
 *     EAX  == the handler's return value            (the resumed `mov ecx,eax` operand)
 *     [esp+4] (the pushed argument) == the Player   (EBX at the site, `mov ebx,ecx` 0x007E73F1)
 *     ESP  == the ESP the stub was entered with     (the engine's frame is walked, not shifted)
 *     EBX/ESI/EDI/EBP, EFLAGS == as the engine left them
 *
 * `scn_name_exec_driver` builds that frame and enters the stub with a `jmp`, exactly as the engine's
 * `E9` does at 0x007E7472; `scn_name_exec_continue` stands where 0x007E7479 stands, captures what the
 * stub left and returns to the driver's cleanup. The driver RETURNS the EAX the continuation saw -
 * the very value 0x007E7479 would consume - and fills `out` with:
 *
 *     +0x00 Flags        EFLAGS at the continuation: the stub's pushfd/popfd must restore the pattern
 *     +0x04 Esp          ESP at the continuation: must equal EnterEsp
 *     +0x08 EnterEsp     the ESP the driver handed the stub (read by the capture from the global)
 *     +0x0C Ebx          EBX at the continuation - the Player, and it is also the pushed argument
 *     +0x10 Esi          ESI at the continuation
 *     +0x14 Edi          EDI at the continuation
 *     +0x18 Ebp          EBP at the continuation: the driver's frame pointer, unchanged
 *     +0x1C FrameEbp     the driver's own frame pointer, recorded by the driver itself
 *     +0x20 Player       the Player the driver handed over (the caller's own copy)
 *     +0x24 ResumeWord   the dword at [EnterEsp] AFTER the stub ran: still the marker it was entered
 *                        with, because the stub must not write the engine's own frame word
 *     +0x28 FlagsBefore  the EFLAGS pattern set BEFORE the stub, for the caller to compare
 *     +0x2C Answer       the EAX at the continuation: what 0x007E7479 consumes
 *     +0x30 Canary[4]    the four frame canaries ABOVE the resume word, read while still intact
 *
 * The frame the driver plants is the engine's caller frame: [esp+0x00] is the word the resume walks
 * (the marker, which the caller also uses as its own token), and the seven words above it are
 * canaries 0x11111111..0x77777777 that the stub must not touch. The flags pattern is 0x246
 * (ZF|PF|bit 1). The stub is entered by a `jmp`, so [esp] is a frame word and NOT a return address:
 * that is why the driver's cleanup lives in the continuation, which ends with `leave; ret` back into
 * the C++ caller.
 */
/* int scn_name_exec_driver(void* stub, unsigned handler, unsigned marker, unsigned player,
 *                           ExecRegs* out)
 *
 *   `handler` is not used by the driver itself: the stub reads the handler from
 *   `[page + kNameHandlerSlot]`, so the caller arms it there. The parameter is kept because the
 *   caller's two runs differ in the handler and in nothing else, and passing it keeps the run
 *   description in one place.
 */
    .globl _scn_name_exec_driver
_scn_name_exec_driver:
    push %ebp
    mov  %esp, %ebp
    sub  $0x48, %esp              /* the driver's own locals; the stub's 44 bytes go BELOW the frame */
    mov  %ebx, -0x1C(%ebp)        /* the C++ caller's EBX */
    mov  %esi, -0x28(%ebp)        /* ...and ESI ... */
    mov  %edi, -0x2C(%ebp)        /* ...and EDI: the continuation gives all three back */
    mov  8(%ebp), %eax
    mov  %eax, -0x08(%ebp)        /* aStub */
    mov  24(%ebp), %eax
    mov  %eax, -0x10(%ebp)        /* aOut */
    mov  16(%ebp), %eax
    mov  %eax, -0x20(%ebp)        /* aMarker */
    mov  20(%ebp), %eax
    mov  %eax, -0x0C(%ebp)        /* aPlayer */
    mov  20(%ebp), %eax
    mov  %eax, _g_nameExecPlayerCopy
    mov  %ebp, _g_nameExecFrameEbp
    /* The engine's frame at the site, from [esp+0x00] up. The driver is entered with a `jmp`, so the
       stub sees [esp] = the marker - the word the resumed 0x007E7479 returns into - and the seven
       words above it are canaries no stub instruction may touch. Pushes run downwards, so the marker
       is pushed LAST: it is [esp+0x00], the word the stub that overran its EAX slot would damage. */
    pushl $0x77777777             /* [esp+0x1C] . canary 7 */
    pushl $0x66666666             /* [esp+0x18] . canary 6 */
    pushl $0x55555555             /* [esp+0x14] . canary 5 */
    pushl $0x44444444             /* [esp+0x10] . canary 4 */
    pushl $0x33333333             /* [esp+0x0C] . canary 3 */
    pushl $0x22222222             /* [esp+0x08] . canary 2 */
    pushl $0x11111111             /* [esp+0x04] . canary 1 */
    push -0x20(%ebp)              /* [esp+0x00] . the resume word: the marker (also the caller's token) */
    pushfl
    pop  %eax
    orl  $0x246, %eax             /* ZF|PF|bit 1: the pattern the stub's pushfd/popfd must restore */
    push %eax
    popfl
    pushfl
    pop  %eax                     /* the flags actually in effect, read back after `popfl` */
    mov  %eax, _g_nameExecFlagsBefore
    mov  %esp, _g_nameExecEntryEsp  /* THE ESP THE STUB IS ENTERED WITH - the stack contract's datum */
    mov  -0x08(%ebp), %eax        /* aStub */
    mov  -0x0C(%ebp), %ebx        /* THE PLAYER: the stub pushes EBX, and the resume keeps it in EBX */
    mov  -0x0C(%ebp), %ecx        /* ...and ECX is the Player too, as `mov ebx,ecx` leaves it */
    movl $0x22222222, %esi        /* the ESI canary: the stub's pushad/popad must give it back */
    movl $0x33333333, %edi        /* ...and the EDI canary */
    jmp  *%eax                    /* *** into the stub, exactly as the `E9` at 0x007E7472 does *** */

/* void scn_name_exec_continue(void)
 *
 *   THE STUB'S OWN CONTINUATION TARGET in this test, standing where `0x007E7479` stands in the
 *   engine. The stub's final `jmp` lands here with:
 *
 *     EAX = the handler's answer   (the operand of the resumed `mov ecx,eax` - THE assertion)
 *     EBX = the Player             (`mov ecx,ebx` at 0x007E7497 keeps using it)
 *     ESP = the stub's entry ESP   (pushad/popad and `push ebx`/`add esp,4` are balanced)
 *
 *   It reads the whole resume contract into `out` while the driver's frame is still intact - the
 *   resume word and the canaries above it especially, because those are what a store that overran
 *   pushad's saved-EAX slot would have damaged - and then restores the C++ caller's callee-saved
 *   registers and returns the answer in EAX.
 */
    .globl _scn_name_exec_continue
_scn_name_exec_continue:
    pushfl
    pop  %edx                     /* EFLAGS as the stub's popfd restored them */
    mov  %esp, %ecx               /* ESP at the continuation: the ESP the stub was entered with */
    push -0x10(%ebp)              /* arg 8: aOut */
    push %ebp                     /* arg 7: EBP (the driver's frame pointer) */
    push %edi                     /* arg 6: EDI */
    push %esi                     /* arg 5: ESI */
    push %ebx                     /* arg 4: EBX - the Player */
    push %ecx                     /* arg 3: ESP at the continuation */
    push %edx                     /* arg 2: EFLAGS */
    push %eax                     /* arg 1: THE ANSWER - the EAX 0x007E7479 would consume */
    call _scn_name_exec_capture
    add  $32, %esp                /* drop the eight arguments */
    mov  -0x1C(%ebp), %ebx        /* the C++ caller's EBX ... */
    mov  -0x28(%ebp), %esi        /* ... ESI ... */
    mov  -0x2C(%ebp), %edi        /* ... and EDI, exactly as the driver received them */
    leave                         /* ESP = the driver's frame, EBP restored, frame discarded */
    ret                           /* ...and EAX is still the answer the stub delivered */

/* void scn_name_exec_capture(unsigned answer, unsigned flags, unsigned espAtEntry, unsigned ebx,
 *                            unsigned esi, unsigned edi, unsigned ebp, ExecRegs* out)
 *
 *   Fills `out` from the registers the stub left and from the frame they point into. It is called
 *   with the frame still intact, so `out->ResumeWord` and `out->Canary[]` are read from the planted
 *   words themselves. Only EAX and
 *   ECX are used as scratch, and EBX is pushed and popped, so nothing here can be mistaken for a
 *   value the STUB left: the caller pushed every register it wants asserted.
 */
    .globl _scn_name_exec_capture
_scn_name_exec_capture:
    push %ebx
    mov  36(%esp), %ebx           /* arg 8: out (after the push: 4 + 8 * 4) */
    mov  8(%esp), %eax            /* arg 1: the answer */
    mov  %eax, 44(%ebx)           /* +0x2C Answer */
    mov  12(%esp), %eax           /* arg 2: EFLAGS */
    mov  %eax, 0(%ebx)            /* +0x00 Flags */
    mov  16(%esp), %eax           /* arg 3: ESP at the continuation */
    mov  %eax, 4(%ebx)            /* +0x04 Esp */
    mov  20(%esp), %eax           /* arg 4: EBX */
    mov  %eax, 12(%ebx)           /* +0x0C Ebx */
    mov  24(%esp), %eax           /* arg 5: ESI */
    mov  %eax, 16(%ebx)           /* +0x10 Esi */
    mov  28(%esp), %eax           /* arg 6: EDI */
    mov  %eax, 20(%ebx)           /* +0x14 Edi */
    mov  32(%esp), %eax           /* arg 7: EBP */
    mov  %eax, 24(%ebx)           /* +0x18 Ebp */
    mov  16(%esp), %ecx           /* the ESP the stub was entered with, i.e. &the planted frame */
    mov  (%ecx), %eax
    mov  %eax, 36(%ebx)           /* +0x24 ResumeWord: MUST still be the marker */
    mov  4(%ecx), %eax
    mov  %eax, 48(%ebx)           /* +0x30 Canary[0] */
    mov  8(%ecx), %eax
    mov  %eax, 52(%ebx)           /* +0x34 Canary[1] */
    mov  12(%ecx), %eax
    mov  %eax, 56(%ebx)           /* +0x38 Canary[2] */
    mov  16(%ecx), %eax
    mov  %eax, 60(%ebx)           /* +0x3C Canary[3] */
    mov  _g_nameExecFlagsBefore, %eax
    mov  %eax, 40(%ebx)           /* +0x28 FlagsBefore */
    mov  _g_nameExecPlayerCopy, %eax
    mov  %eax, 32(%ebx)           /* +0x20 Player */
    mov  _g_nameExecEntryEsp, %eax
    mov  %eax, 8(%ebx)            /* +0x08 EnterEsp */
    mov  _g_nameExecFrameEbp, %eax
    mov  %eax, 28(%ebx)           /* +0x1C FrameEbp */
    mov  44(%ebx), %eax           /* RETURN THE ANSWER: the caller returns it, so the driver's own
                                     result IS the EAX 0x007E7479 would consume */
    pop  %ebx
    ret

/* const wchar_t* scn_name_exec_argprobe(unsigned handle)
 *   THE ARGUMENT + EAX PROBE, in assembly so no compiler ABI sits between the stub and the
 *   observation. The stub calls it CDECL with `push ebx` as the argument, so the handle the stub
 *   actually pushed is at `[esp+4]` - THE STACK, not a register: reading ECX here would observe the
 *   driver's own register (the engine leaves the Player in ECX at the site, but nothing consumes it
 *   at the resume) and would not validate the pushed argument.
 *   It records the handle in `_g_nameExecLastArg` and returns the word at `Player+0x28`, which the
 *   test primes with a process-lifetime literal - so the EAX the resume consumes is asserted exactly.
 *   It touches NO other register and no stack slot, so every frame canary stays whatever the stub
 *   left.
 */
    .globl _scn_name_exec_argprobe
_scn_name_exec_argprobe:
    mov  4(%esp), %ecx            /* the cdecl argument: the value the stub PUSHED */
    mov  %ecx, _g_nameExecLastArg
    mov  0x28(%ecx), %eax
    ret

/* ==================== THE SPAWN-IDENTITY SEAM'S EXECUTED STUB (section 8e) ======================
 *
 * The seam's stub returns its answer to engine code: its
 * final `jmp` lands on `0x008D1CBC` (`add eax,edi`), so the EAX it leaves IS the draw's offset and
 * the engine's own epilogue turns it into the result. That makes three things worth executing rather
 * than reading:
 *
 *   * the ARGUMENTS. Three pushes in cdecl order, and a swapped pair would steer the WRONG hero while
 *     every byte check still passed. The probe below encodes all three positionally, so the test can
 *     see which register arrived in which parameter.
 *   * the REPLAY. The two stolen instructions run BEFORE the handler, so the handler's arguments
 *     include the value the ENGINE'S OWN `cvttss2si` produced from xmm1/xmm3. The driver plants
 *     those two floats, so `offset` is a computed value the test predicts (5.5f -> 5) rather than a
 *     constant it hands over: if the stub stopped replaying the pair, the offset would be garbage.
 *   * the STACK AND REGISTER CONTRACT. The stub is entered by a `jmp` from the engine's own code, so
 *     ESP must come back exactly, EDI (MIN) and ESI (RANGE) must survive for the engine's own `add`
 *     and pops, and the frame words above the entry ESP must be untouched.
 *
 * `scn_getrand_exec_driver(stub, min, range, out)` plants the register state `World_GetRand` has at
 * 0x008D1CB4 (EDI = MIN, ESI = RANGE, xmm1/xmm3 = the two floats), enters the stub with a `jmp`
 * exactly as the `E9` at the site does, and returns the EAX the continuation saw - the very value
 * `add eax,edi` would consume. `out` is the same `ExecRegs` record the name stub's test uses; the
 * fields that have no meaning here (`Player`, `FrameEbp`) are left as the caller zeroed them.
 */
    .globl _scn_getrand_exec_driver
_scn_getrand_exec_driver:
    push %ebx
    push %esi
    push %edi
    push %ebp
    /* [esp+0x10] = return address, +0x14 = stub, +0x18 = min, +0x1C = range, +0x20 = out */
    mov  0x20(%esp), %eax
    mov  %eax, _g_grExecOut
    mov  0x14(%esp), %eax
    mov  %eax, _g_grExecStub
    mov  0x18(%esp), %edi         /* EDI = MIN, exactly as `mov edi,[esp+0xC]` leaves it */
    mov  0x1C(%esp), %esi         /* ESI = RANGE, exactly as `sub esi,edi` leaves it */
    movss _kGrExecXmm1, %xmm1     /* the two floats the replayed pair converts */
    movss _kGrExecXmm3, %xmm3
    pushl $0xA7A7A7A7             /* [esp+0x1C] . seam canary 7 */
    pushl $0xA6A6A6A6             /* [esp+0x18] . seam canary 6 */
    pushl $0xA5A5A5A5             /* [esp+0x14] . seam canary 5 */
    pushl $0xA4A4A4A4             /* [esp+0x10] . seam canary 4 */
    pushl $0xA3A3A3A3             /* [esp+0x0C] . seam canary 3 */
    pushl $0xA2A2A2A2             /* [esp+0x08] . seam canary 2 */
    pushl $0xA1A1A1A1             /* [esp+0x04] . seam canary 1 */
    pushl $0xCAFEBABE             /* [esp+0x00] . the resume word */
    pushfl
    pop  %eax
    orl  $0x246, %eax
    push %eax
    popfl
    pushfl
    pop  %eax
    mov  %eax, _g_grExecFlagsBefore
    mov  %esp, _g_grExecEntryEsp
    movl $0x11112222, %ebx        /* the EBX canary: the stub's pushad/popad must give it back */
    mov  _g_grExecStub, %eax
    jmp  *%eax                    /* *** into the stub, exactly as the `E9` at 0x008D1CB4 does *** */

/* void scn_getrand_exec_continue(void)
 *   THE STUB'S OWN CONTINUATION TARGET in this test, standing where `0x008D1CBC` stands in the
 *   engine. The stub's final `jmp` lands here with EAX = the offset the engine's `add eax,edi` is
 *   about to consume, EDI = MIN and ESI = RANGE still in place, and ESP back at the entry ESP. */
    .globl _scn_getrand_exec_continue
_scn_getrand_exec_continue:
    pushfl
    pop  %edx                     /* EFLAGS as the stub's popfd restored them */
    mov  %esp, %ecx               /* ESP at the continuation: must equal the entry ESP */
    push _g_grExecOut             /* arg7: out  (pushed FIRST, so it lands at the TOP) */
    push %ebx                     /* arg6: EBX (the canary) */
    push %esi                     /* arg5: ESI (RANGE) */
    push %edi                     /* arg4: EDI (MIN) */
    push %ecx                     /* arg3: ESP at the continuation */
    push %edx                     /* arg2: EFLAGS */
    push %eax                     /* arg1: THE ANSWER - what `add eax,edi` would consume */
    call _scn_getrand_exec_capture
    add  $28, %esp                /* drop the seven arguments */
    add  $32, %esp                /* drop the planted frame (the resume word + 7 canaries) */
    pop  %ebp                     /* ...and the driver's own saved registers, exactly as it left them */
    pop  %edi
    pop  %esi
    pop  %ebx
    ret                           /* EAX is still the answer the stub delivered */

/* void scn_getrand_exec_capture(unsigned answer, unsigned flags, unsigned espAtEntry, unsigned edi,
 *                               unsigned esi, unsigned ebx, ExecRegs* out) */
    .globl _scn_getrand_exec_capture
_scn_getrand_exec_capture:
    push %ebx
    mov  32(%esp), %ebx           /* arg7: out (after the push: 4 + 6 * 4 + 4) */
    mov  8(%esp), %eax            /* arg1: the answer */
    mov  %eax, 44(%ebx)           /* +0x2C Answer */
    mov  12(%esp), %eax           /* arg2: EFLAGS */
    mov  %eax, 0(%ebx)            /* +0x00 Flags */
    mov  16(%esp), %eax           /* arg3: ESP at the continuation */
    mov  %eax, 4(%ebx)            /* +0x04 Esp */
    mov  20(%esp), %eax           /* arg4: EDI */
    mov  %eax, 20(%ebx)           /* +0x14 Edi */
    mov  24(%esp), %eax           /* arg5: ESI */
    mov  %eax, 16(%ebx)           /* +0x10 Esi */
    mov  28(%esp), %eax           /* arg6: EBX */
    mov  %eax, 12(%ebx)           /* +0x0C Ebx */
    mov  16(%esp), %ecx           /* the ESP the stub was entered with */
    mov  (%ecx), %eax
    mov  %eax, 36(%ebx)           /* +0x24 ResumeWord: MUST still be the marker */
    mov  4(%ecx), %eax
    mov  %eax, 48(%ebx)           /* +0x30 Canary[0] */
    mov  8(%ecx), %eax
    mov  %eax, 52(%ebx)           /* +0x34 Canary[1] */
    mov  12(%ecx), %eax
    mov  %eax, 56(%ebx)           /* +0x38 Canary[2] */
    mov  16(%ecx), %eax
    mov  %eax, 60(%ebx)           /* +0x3C Canary[3] */
    mov  _g_grExecFlagsBefore, %eax
    mov  %eax, 40(%ebx)           /* +0x28 FlagsBefore */
    mov  _g_grExecEntryEsp, %eax
    mov  %eax, 8(%ebx)            /* +0x08 EnterEsp */
    mov  44(%ebx), %eax           /* RETURN THE ANSWER */
    pop  %ebx
    ret

/* unsigned scn_getrand_exec_probe(unsigned min, unsigned range, unsigned offset)
 *   THE ARGUMENT PROBE, in assembly so no compiler ABI sits between the stub and the observation.
 *   It records all three cdecl arguments in `_g_grExecArgs` and answers a POSITIONAL encoding of
 *   them - `(min << 16) | (range << 8) | offset` - so a swapped push pair cannot pass: the stub's
 *   own byte checks would still be green, and only the order of the pushes is under test here. */
    .globl _scn_getrand_exec_probe
_scn_getrand_exec_probe:
    mov  4(%esp), %eax            /* arg1: MIN */
    mov  %eax, _g_grExecArgs+0
    mov  8(%esp), %ecx            /* arg2: RANGE */
    mov  %ecx, _g_grExecArgs+4
    mov  12(%esp), %edx           /* arg3: the engine's own OFFSET */
    mov  %edx, _g_grExecArgs+8
    shl  $16, %eax
    shl  $8, %ecx
    or   %ecx, %eax
    or   %edx, %eax
    ret

    .data
    .globl _g_grExecEntryEsp
_g_grExecEntryEsp:
    .long 0
    .globl _g_grExecFlagsBefore
_g_grExecFlagsBefore:
    .long 0
    .globl _g_grExecOut
_g_grExecOut:
    .long 0
    .globl _g_grExecStub
_g_grExecStub:
    .long 0
    .globl _g_grExecArgs
_g_grExecArgs:
    .long 0
    .long 0
    .long 0
    .globl _kGrExecXmm1
_kGrExecXmm1:
    .float 5.5                    /* -> cvttss2si -> 5: the offset the test predicts */
    .globl _kGrExecXmm3
_kGrExecXmm3:
    .float 0.0

    .globl _g_nameExecFlagsBefore
_g_nameExecFlagsBefore:
    .long 0
    .globl _g_nameExecPlayerCopy
_g_nameExecPlayerCopy:
    .long 0
    .globl _g_nameExecEntryEsp
_g_nameExecEntryEsp:
    .long 0
    .globl _g_nameExecFrameEbp
_g_nameExecFrameEbp:
    .long 0
    .globl _g_nameExecLastArg
_g_nameExecLastArg:
    .long 0
    .globl _g_fakeNarrowCalls
_g_fakeNarrowCalls:
    .long 0
    .globl _g_fakeWideCalls
_g_fakeWideCalls:
    .long 0
