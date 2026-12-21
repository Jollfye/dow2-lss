/*
 * Entry stub for the Validate detour.
 *
 * The game-state telemetry redirects the game's GameInfo::Validate entry with a 5-byte
 * `jmp` to ValidateDetourEntry.  Because that is a *jump* and not a call, the
 * stack on arrival is exactly as the game's caller left it:
 *
 *     [esp +  0] = return address into the game
 *     [esp +  4] = void*     gi
 *     [esp +  8] = int       strictTeams
 *     [esp + 12] = int*      outCode
 *     [esp + 16] = the saved frame pointer
 *     [esp + 20] = the wrapper's caller return address (used for early-route attribution)
 *
 * The detour must know that stack pointer.  It used to be recovered in C++ as
 * `(void**)((char*)&gi - 4)`, which silently assumes the compiler emits a plain
 * `push ebp / mov ebp,esp` frame with the first argument at [ebp+8].  GCC 16 no
 * longer does that for this function: the MinGW ABI gives `long long` 8-byte
 * alignment, so a large frame is realigned on entry
 *
 *     lea  0x4(%esp),%ecx
 *     and  $0xfffffff8,%esp      <- EBP now points into a moved frame
 *     push -0x4(%ecx)
 *     push %ebp
 *     mov  %esp,%ebp
 *
 * after which `&gi - 4` no longer lands on the entry stack pointer at all (the
 * frame check caught it: every entry field read back as zero).  No honest
 * compiler flag removes that prologue, because the alignment requirement is
 * real - only promising the compiler a stack alignment the game does not
 * guarantee would, and that would then be a live misalignment bug.
 *
 * Capturing ESP here, in eight instructions, removes the dependency instead of
 * papering over it: the C implementation receives the entry stack pointer as an
 * ordinary argument, so it no longer has any assumption about its own frame.
 *
 * The stub also reproduces the original stdcall cleanup (`ret 12`), so the
 * game's caller sees its stack restored exactly as if Validate had returned
 * normally.
 */
    .text
    .globl  _ValidateDetourEntry@12
    .def    _ValidateDetourEntry@12; .scl 2; .type 32; .endef
_ValidateDetourEntry@12:
    movl    %esp, %eax          /* eax = entry stack pointer               */
    pushl   %eax                /* 4th argument: void** entry              */
    pushl   16(%esp)            /* outCode     - entry_esp + 12            */
    pushl   16(%esp)            /* strictTeams - entry_esp +  8            */
    pushl   16(%esp)            /* gi          - entry_esp +  4            */
    call    _ValidateDetourImpl@16
    ret     $12                 /* stdcall: the callee already popped 16   */
