/* XHG Turbo X V0.8 — dynamic tasks: fork, pipe IPC, scheduler
 * (lingguang rewrite). Extends V0.7's fixed two-task round-robin to an
 * 8-slot table with dynamic creation:
 *
 *   - FORK syscall: clones the caller's trapframe into a free slot,
 *     copies the caller's whole 2MiB user-stack region into the child's
 *     slot (child RSP shifted by the region difference), child RAX = 0,
 *     parent RAX = child id. Same code, same RIP, own stack.
 *   - PIPE: one global 256-byte ring buffer, non-blocking read/write
 *     syscalls. Atomic without locks: syscalls run with IF=0 and
 *     preemption only happens in ring 3.
 *   - Task exit frees the kernel stack back to the heap (meminfo shows
 *     it come back); slots are reusable.
 *
 * Task i's user stack: top = 0x02400000 + i*2MiB, region exactly one
 * 2MiB PD entry below the top, all inside the user window below the
 * KASLR floor. Slots 0-2 are pre-mapped user at init; later slots are
 * mapped on fork. The demand-paging window (see intr.c) starts above
 * the highest task stack.
 */
#include "xhg.h"

#define TASK_MAX        8
#define KSTACK_SIZE     8192
#define QUANTUM_TICKS   15          /* ~150 ms at 100 Hz */
#define FRAME_QWORDS    21
#define FRAME_BYTES     (FRAME_QWORDS * 8)

#define USER_STACK_BASE 0x02400000ull
#define STACK_STRIDE    0x200000ull

#define PIPE_CAP        256

struct task {
    u64  ksp;             /* saved frame base (what RDI carried) */
    u64  ksp_top;         /* top of the kernel stack; 0 = slot free */
    u64  user_stack_top;
    int  alive;
};

static struct task tasks[TASK_MAX];
static int  current          = -1;
static int  scheduler_active = 0;
static u64  slice_ticks      = 0;

/* pipe: single global ring buffer */
static u8  pipe_buf[PIPE_CAP];
static u32 pipe_head, pipe_tail;

/* xhg_tss lives in user.c; RSP0 sits at +4. */
extern u8 xhg_tss[104];

static void tss_set_rsp0(u64 v)
{
    *(u32 *)(xhg_tss + 4) = (u32)v;
}

/* in user_asm.S */
void task_switch_asm(u64 ksp);
void save_kernel_rsp(void);

/* one 2MiB stack region, 8 bytes at a time */
static void stack_copy(u64 dst, u64 src)
{
    u64 *d = (u64 *)dst;
    u64 *s = (u64 *)src;
    for (u64 i = 0; i < STACK_STRIDE / 8; i++)
        d[i] = s[i];
}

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

/* Free the dying task's slot. Safe to run ON its own kernel stack:
 * kfree only touches block headers below the payload, and nothing can
 * allocate before the stack switch / trampoline (single CPU, IF=0). */
static void retire_current(void)
{
    int me = current;
    kfree((void *)(tasks[me].ksp_top - KSTACK_SIZE));
    tasks[me].alive = 0;
    tasks[me].ksp = 0;
    tasks[me].ksp_top = 0;
    tasks[me].user_stack_top = 0;
}

/* Current task finished (EXIT syscall or ring-3 crash). Runs on the
 * RSP0 stack with IF=0. Marks it dead and moves on; when nothing is
 * left, tears the scheduler down and trampolines back to the shell. */
void task_current_done(void)
{
    if (!scheduler_active || current < 0)
        user_exit_trampoline();               /* noreturn: single-run path */

    int me = current;
    retire_current();

    int next = pick_next(me);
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

/* FORK: clone the caller into a free slot. parent_frame is the syscall
 * frame: [0..14]=r15..rax, [15]=RIP, [16]=CS, [17]=RFLAGS, [18]=RSP,
 * [19]=SS. Returns the child id (parent's RAX); the child wakes with
 * RAX = 0 at the same RIP. -1 on table/heap exhaustion. */
i64 task_fork(u64 *parent_frame)
{
    if (!scheduler_active || current < 0)
        return -1;

    int slot = -1;
    for (int i = 0; i < TASK_MAX; i++) {
        if (tasks[i].ksp_top == 0) {
            slot = i;
            break;
        }
    }
    if (slot < 0)
        return -1;                            /* table full */

    u8 *kstack = kmalloc(KSTACK_SIZE);
    if (kstack == 0)
        return -1;                            /* heap exhausted */

    struct task *parent = &tasks[current];
    struct task *child  = &tasks[slot];

    child->ksp_top = (u64)kstack + KSTACK_SIZE;
    child->user_stack_top = USER_STACK_BASE + (u64)slot * STACK_STRIDE;
    child->alive = 1;

    /* map the child's stack region for ring 3, then clone the parent's
     * whole 2MiB region so locals survive the clone */
    pd_allow_user((int)((child->user_stack_top - STACK_STRIDE) >> 21));
    stack_copy(child->user_stack_top - STACK_STRIDE,
               parent->user_stack_top - STACK_STRIDE);

    /* child trapframe = parent's syscall frame rebuilt as IRQ layout */
    u64 *f = (u64 *)((child->ksp_top - FRAME_BYTES) & ~15ull);
    for (int q = 0; q < FRAME_QWORDS; q++)
        f[q] = 0;
    for (int q = 0; q < 15; q++)
        f[1 + q] = parent_frame[q];
    f[0]  = 0;                                /* vector */
    f[15] = 0;                                /* child RAX = 0 */
    f[16] = parent_frame[15];                 /* RIP: same code */
    f[17] = parent_frame[16];                 /* CS */
    f[18] = parent_frame[17];                 /* RFLAGS */
    f[19] = parent_frame[18] +
            (child->user_stack_top - parent->user_stack_top);  /* RSP */
    f[20] = parent_frame[19];                 /* SS */
    child->ksp = (u64)f;

    return (i64)slot;
}

/* ---- pipe: single global ring buffer, non-blocking ---- */

u64 pipe_write(const u8 *buf, u64 len)
{
    u64 n = 0;
    while (n < len) {
        u32 next = (pipe_head + 1) % PIPE_CAP;
        if (next == pipe_tail)
            break;                            /* full */
        pipe_buf[pipe_head] = buf[n++];
        pipe_head = next;
    }
    return n;
}

u64 pipe_read(u8 *buf, u64 len)
{
    u64 n = 0;
    while (n < len && pipe_tail != pipe_head) {
        buf[n++] = pipe_buf[pipe_tail];
        pipe_tail = (pipe_tail + 1) % PIPE_CAP;
    }
    return n;
}

/* Launch the initial task (slot 0). The demo program forks the rest.
 * Called from the tasks_go wrapper, which has already parked the shell
 * stack — when every task is done, task_current_done() trampolines
 * straight back to cmd_tasks. */
void tasks_start(u64 entry)
{
    u8 *kstack = kmalloc(KSTACK_SIZE);
    if (kstack == 0) {
        console_puts("tasks: kernel heap exhausted\n");
        return;
    }
    tasks[0].ksp_top = (u64)kstack + KSTACK_SIZE;
    tasks[0].user_stack_top = USER_STACK_BASE;
    tasks[0].alive = 1;

    /* synthetic IRQ frame at the stack bottom, 16-byte aligned */
    u64 *f = (u64 *)((tasks[0].ksp_top - FRAME_BYTES) & ~15ull);
    for (int q = 0; q < FRAME_QWORDS; q++)
        f[q] = 0;
    f[0]  = 0;                              /* vector */
    f[10] = 0;                              /* RDI = task id 0 */
    f[16] = entry;                          /* RIP */
    f[17] = 0x23;                           /* CS: user code */
    f[18] = 0x202;                          /* RFLAGS: IF | reserved */
    f[19] = tasks[0].user_stack_top;        /* RSP */
    f[20] = 0x1B;                           /* SS: user data */
    tasks[0].ksp = (u64)f;

    scheduler_active = 1;
    switch_to(0);                           /* noreturn into task 0 */
}
