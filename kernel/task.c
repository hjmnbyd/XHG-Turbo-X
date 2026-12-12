/* XHG Turbo X V0.7 — preemptive two-task scheduler (lingguang rewrite).
 * A fixed 2-entry task table. Each task owns a kernel stack carved from
 * the real kernel heap (kmalloc, deliberately never freed — meminfo shows
 * the 2x8KB), a user stack (A: 0x02400000, B: 0x02600000) and a saved
 * kernel frame pointer (ksp).
 *
 * Tasks are born as synthetic IRQ frames (same layout intr_asm.S's
 * IRQ_STUB produces, no error-code slot):
 *   [0]      vector (0)
 *   [1..15]  r15..rax   (RDI = frame[10] = task id)
 *   [16..20] RIP, CS=0x23, RFLAGS=0x202, RSP=user stack top, SS=0x1B
 * task_switch_asm() loads ksp and iretq's straight into ring 3.
 *
 * Preemption: intr_irq_handler (IRQ0) calls task_timer_tick() after the
 * EOI; only frames from ring 3 (CS & 3 == 3) may be preempted, so kernel
 * context (syscalls, shell) is never switched away mid-flight.
 */
#include "xhg.h"

#define TASK_MAX        2
#define KSTACK_SIZE     8192
#define QUANTUM_TICKS   15          /* ~150 ms at 100 Hz */
#define FRAME_QWORDS    21
#define FRAME_BYTES     (FRAME_QWORDS * 8)

#define USER_STACK_A    0x02400000ull
#define USER_STACK_B    0x02600000ull

struct task {
    u64  ksp;             /* saved frame base (what RDI carried) */
    u64  ksp_top;         /* top of the kernel stack */
    u64  user_stack_top;
    int  alive;
};

static struct task tasks[TASK_MAX];
static int  current          = -1;
static int  scheduler_active = 0;
static u64  slice_ticks      = 0;

/* xhg_tss lives in user.c (non-static since V0.7); RSP0 sits at +4. */
extern u8 xhg_tss[104];

static void tss_set_rsp0(u64 v)
{
    *(u32 *)(xhg_tss + 4) = (u32)v;
}

/* in user_asm.S */
void task_switch_asm(u64 ksp);
void save_kernel_rsp(void);

int task_current_id(void)
{
    return scheduler_active ? current : 0;
}

int task_scheduler_active(void)
{
    return scheduler_active;
}

static int pick_next(int from)
{
    for (int i = 1; i <= TASK_MAX; i++) {
        int n = (from + i) % TASK_MAX;
        if (tasks[n].alive)
            return n;
    }
    return -1;
}

/* Switch to task n: arm RSP0 for its next ring3->ring0 entry, then
 * iretq out of its saved/synthetic frame. Never returns. */
static void switch_to(int n)
{
    current = n;
    slice_ticks = 0;
    tss_set_rsp0(tasks[n].ksp_top);
    task_switch_asm(tasks[n].ksp);
}

/* Current task finished (EXIT syscall or ring-3 crash). Runs on the
 * RSP0 stack with IF=0. Marks it dead and moves on; when nothing is
 * left, tears the scheduler down and trampolines back to the shell. */
void task_current_done(void)
{
    if (!scheduler_active || current < 0)
        user_exit_trampoline();               /* noreturn: single-run path */

    tasks[current].alive = 0;

    int next = pick_next(current);
    if (next >= 0)
        switch_to(next);                      /* noreturn */

    scheduler_active = 0;
    current = -1;
    user_exit_trampoline();                   /* noreturn: back to cmd_tasks */
}

/* IRQ0 hook, called after ticks++ and the EOI. frame is the IRQ frame:
 * [0]=vector, [1..15]=r15..rax, [16]=RIP, [17]=CS, [18]=RFLAGS,
 * [19]=RSP, [20]=SS. Only ring-3 frames get preempted. */
void task_timer_tick(u64 *frame)
{
    if (!scheduler_active || current < 0)
        return;
    if ((frame[17] & 3) != 3)
        return;

    slice_ticks++;
    if (slice_ticks < QUANTUM_TICKS)
        return;

    int next = pick_next(current);
    if (next < 0)
        return;                               /* alone: keep running */

    tasks[current].ksp = (u64)frame;          /* park the live frame */
    switch_to(next);                          /* noreturn */
}

/* Launch two ring-3 tasks running the same program. Called from the
 * tasks_go wrapper, which has already parked the shell stack — when
 * both tasks are done, task_current_done() trampolines straight back
 * to cmd_tasks. */
void tasks_start(u64 entry)
{
    for (int i = 0; i < TASK_MAX; i++) {
        u8 *kstack = kmalloc(KSTACK_SIZE);
        if (kstack == 0) {
            console_puts("tasks: kernel heap exhausted\n");
            return;
        }
        tasks[i].ksp_top      = (u64)kstack + KSTACK_SIZE;
        tasks[i].user_stack_top = (i == 0) ? USER_STACK_A : USER_STACK_B;
        tasks[i].alive        = 1;

        /* synthetic IRQ frame at the stack bottom, 16-byte aligned */
        u64 *f = (u64 *)((tasks[i].ksp_top - FRAME_BYTES) & ~15ull);
        for (int q = 0; q < FRAME_QWORDS; q++)
            f[q] = 0;
        f[0]  = 0;                              /* vector */
        f[10] = (u64)i;                         /* RDI = task id */
        f[16] = entry;                          /* RIP */
        f[17] = 0x23;                           /* CS: user code */
        f[18] = 0x202;                          /* RFLAGS: IF | reserved */
        f[19] = tasks[i].user_stack_top;        /* RSP */
        f[20] = 0x1B;                           /* SS: user data */
        tasks[i].ksp = (u64)f;
    }

    scheduler_active = 1;
    switch_to(0);                               /* noreturn into task A */
}
