/* XHG Turbo X V0.6 — ring 3 switch assembly (lingguang rewrite).
 * Three jobs: load the fresh GDT + TSS, launch a ring-3 program via
 * iretq, and unwind a ring-3 EXIT back onto the kernel stack.
 */
.text

/* void gdt_tss_load(void)
 * lgdt the new GDT, reload CS with a far return (the old CS still
 * caches stage2's selector 0x18, which is USER DATA in the new GDT —
 * an iretq at CPL0 would #GP on it), reload the data selectors, then
 * arm the TSS. Must run with IF=0, before intr_init(). */
.globl gdt_tss_load
gdt_tss_load:
    lgdt lgdt_desc
    leaq 1f(%rip), %rax
    pushq $0x08
    pushq %rax
    lretq
1:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %ss
    sub $8, %rsp
    movw $0x28, (%rsp)
    ltr (%rsp)                  /* ltr takes a memory operand */
    add $8, %rsp
    ret

/* void user_go(u64 entry, u64 stack)
 * Save the kernel RSP, then build a ring-3 interrupt frame on the user
 * stack and iretq into it: SS=0x1B, RSP=stack, RFLAGS=IF|1, CS=0x23,
 * RIP=entry. */
.globl user_go
user_go:
    movq %rsp, kernel_rsp
    movq %rsi, %rsp
    pushq $0x1B
    pushq %rsi
    pushq $0x202
    pushq $0x23
    pushq %rdi
    iretq

/* void user_go_argv(u64 entry, u64 rsp, u64 argc, u64 argv)
 * V0.11: same as user_go, but the launched program starts with the
 * argument ABI — RDI=argc, RSI=argv. The iretq frame is built first,
 * then the argument registers are loaded (they are call-preserved
 * across the pushes since nothing else touches them). */
.globl user_go_argv
user_go_argv:
    movq %rsp, kernel_rsp
    movq %rsi, %rsp
    pushq $0x1B
    pushq %rsi
    pushq $0x202
    pushq $0x23
    pushq %rdi
    movq %rdx, %rdi                 /* RDI = argc */
    movq %rcx, %rsi                 /* RSI = argv */
    iretq

/* void user_exit_trampoline(void) — noreturn
 * Called from the EXIT syscall path (running on the RSP0 stack).
 * Abandon that stack, restore the kernel RSP saved by user_go, re-enable
 * interrupts and return into cmd_run's frame. */
.globl user_exit_trampoline
user_exit_trampoline:
    movq kernel_rsp, %rsp
    sti
    ret

/* void save_kernel_rsp(void)
 * Park the current kernel RSP (the shell stack) before tasks_start()
 * iretq's into the first task. task_current_done() trampolines back
 * here when every task is gone. */
.globl save_kernel_rsp
save_kernel_rsp:
    movq %rsp, kernel_rsp
    ret

/* void tasks_go_argv(u64 entry, u64 rsp, u64 argc, u64 argv) — V0.11.
 * Called from cmd_tasks. Parks the shell RSP, then drops the parked
 * pointer one slot lower so the exit trampoline returns STRAIGHT back
 * to cmd_tasks — never back into tasks_start_argv, which would
 * resurrect task A on its (by then clobbered) synthetic frame. The
 * argument registers pass through to tasks_start_argv untouched. */
.globl tasks_go_argv
tasks_go_argv:
    call save_kernel_rsp        /* kernel_rsp -> [ret into tasks_go_argv] */
    addq $8, kernel_rsp         /* -> [ret into cmd_tasks] */
    call tasks_start_argv       /* builds frames, iretq into task A */
    ret                          /* only on heap exhaustion */

/* void tasks_go_bg_argv(u64 entry, u64 rsp, u64 argc, u64 argv) — V0.11.
 * Same parking trick as tasks_go_argv, but the timer tick trampolines
 * the CPU back into cmd_runbg's poll loop every quantum, so the shell
 * keeps reading commands while the task runs. */
.globl tasks_go_bg_argv
tasks_go_bg_argv:
    call save_kernel_rsp        /* kernel_rsp -> [ret into tasks_go_bg_argv] */
    addq $8, kernel_rsp         /* -> [ret into cmd_runbg] */
    call tasks_start_bg_argv    /* builds frames, iretq into task 0 */
    ret                          /* only on heap exhaustion */

/* void shell_resume_asm(void) — noreturn
 * Called from the timer tick in background mode: abandon the IRQ frame
 * on RSP0, restore the parked shell RSP and return into cmd_runbg's
 * poll loop. Interrupts were enabled in the preempted ring-3 frame. */
.globl shell_resume_asm
shell_resume_asm:
    movq kernel_rsp, %rsp
    sti
    ret

/* void task_switch_asm(u64 ksp) — noreturn
 * Context switch: load a task's saved/synthetic IRQ frame and iretq
 * into it. Frame layout (see task.c): [0]=vector, [1..15]=r15..rax,
 * [16..20]=RIP,CS,RFLAGS,RSP,SS. */
.globl task_switch_asm
task_switch_asm:
    movq %rdi, %rsp
    addq $8, %rsp              /* skip the vector slot */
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
    iretq

.data
.align 8
lgdt_desc:
    .word 0x37                  /* GDT limit: 7 entries = 56 bytes */
    .quad xhg_gdt               /* absolute address of the GDT */

.globl kernel_rsp
kernel_rsp:
    .quad 0
