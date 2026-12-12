/* XHG Turbo X V0.5 — interrupt stubs (lingguang rewrite).
 * Frame layout (stack grows down, frame base = RSP after SAVE_GPRS
 * plus the vector push, i.e. what RDI points at):
 *   [0]     vector (pushed last by the stub -> lowest address)
 *   [1..15] r15, r14, ..., rax   (SAVE_GPRS order)
 *   [16]    error code (real, or synthetic 0 for no-err exceptions)
 *   [17..21] RIP, CS, RFLAGS, RSP, SS
 * The vector is passed on the stack; RDI carries the frame pointer and
 * is restored from the block, so no interrupted GPR is clobbered.
 */
.text

.macro SAVE_GPRS
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
.endm

.macro RESTORE_GPRS
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
.endm

.macro EXC_STUB n, has_err
exc_stub_\n:
    .if !\has_err
    pushq $0
    .endif
    SAVE_GPRS
    pushq $\n
    movq %rsp, %rdi
    call intr_exc_handler
    addq $8, %rsp
    RESTORE_GPRS
    addq $8, %rsp          /* discard error code (real or synthetic) */
    iretq
.endm

.irp v, 0,1,2,3,4,5,6,7,9,15,16,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    EXC_STUB \v, 0
.endr
.irp v, 8,10,11,12,13,14,17
    EXC_STUB \v, 1
.endr

.macro IRQ_STUB n
irq_stub_\n:
    SAVE_GPRS
    pushq $\n
    movq %rsp, %rdi
    call intr_irq_handler
    addq $8, %rsp
    RESTORE_GPRS
    iretq
.endm

.irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    IRQ_STUB \n
.endr

/* ---- syscall stub for the int 0x80 gate (V0.6) ----
 * No vector and no error code are pushed: the CPU frame is
 * RIP,CS,RFLAGS,RSP,SS and SAVE_GPRS sits below it. Frame seen by the
 * handler: [0..14]=r15..rax (RAX=[14], RDI=[9], RSI=[10]),
 * [15]=RIP, [16]=CS, [17]=RFLAGS, [18]=RSP, [19]=SS.
 * Runs on the RSP0 stack when entered from ring 3. */
.globl syscall_stub
syscall_stub:
    SAVE_GPRS
    movq %rsp, %rdi
    call syscall_int_handler
    RESTORE_GPRS
    iretq

/* ---- table of 256 stub pointers ---- */
.data
.globl intr_stub_table
intr_stub_table:
    .quad exc_stub_0, exc_stub_1, exc_stub_2, exc_stub_3
    .quad exc_stub_4, exc_stub_5, exc_stub_6, exc_stub_7
    .quad exc_stub_8, exc_stub_9, exc_stub_10, exc_stub_11
    .quad exc_stub_12, exc_stub_13, exc_stub_14, exc_stub_15
    .quad exc_stub_16, exc_stub_17, exc_stub_18, exc_stub_19
    .quad exc_stub_20, exc_stub_21, exc_stub_22, exc_stub_23
    .quad exc_stub_24, exc_stub_25, exc_stub_26, exc_stub_27
    .quad exc_stub_28, exc_stub_29, exc_stub_30, exc_stub_31
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    .quad irq_stub_\n
    .endr
    /* vectors 0x30..0xFF: reuse exception stub 31 (should never fire) */
    .rept 208
    .quad exc_stub_31
    .endr
