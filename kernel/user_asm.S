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

/* void user_exit_trampoline(void) — noreturn
 * Called from the EXIT syscall path (running on the RSP0 stack).
 * Abandon that stack, restore the kernel RSP saved by user_go, re-enable
 * interrupts and return into cmd_run's frame. */
.globl user_exit_trampoline
user_exit_trampoline:
    movq kernel_rsp, %rsp
    sti
    ret

.data
.align 8
lgdt_desc:
    .word 0x37                  /* GDT limit: 7 entries = 56 bytes */
    .quad xhg_gdt               /* absolute address of the GDT */

.globl kernel_rsp
kernel_rsp:
    .quad 0
