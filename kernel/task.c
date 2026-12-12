/* XHG Turbo X V0.9 — dynamic tasks: fork, pipe IPC, scheduler
 * (lingguang rewrite). Extends V0.8's fork/pipe/demand-paging with:
 *
 *   - WAIT: dead tasks become zombies (exit code kept, kernel stack
 *     freed, slot held until the parent reaps it via WAIT, which
 *     returns the packed child id + exit code).
 *   - KILL: async termination. The target dies at its next ring-3
 *     timer tick with exit code -2 (signaled).
 *   - BRK: user heap break inside the grow window; pages materialize
 *     through the existing demand-paging path.
 *   - Background mode: the shell parks into a poll loop; the timer
 *     tick alternates between the bg task and the shell, so the user
 *     can keep typing commands while a ring-3 task runs.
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

/* exit codes with special meaning for WAIT */
#define XHG_EXIT_SIGNALED (-2)      /* killed via KILL */

struct task {
    u64  ksp;             /* saved frame base (what RDI carried) */
    u64  ksp_top;         /* top of the kernel stack; 0 = slot free */
    u64  user_stack_top;
    int  alive;
    int  zombie;          /* dead, exit code kept until reaped */
    i64  exit_code;
    int  parent;          /* slot of the forker, -1 for the initial task */
    int  kill_pending;    /* KILL received, dies at next ring-3 tick */
};

static struct task tasks[TASK_MAX];
static int  current          = -1;
static int  scheduler_active = 0;
static int  bg_mode          = 0;   /* shell parked in the poll loop */
static u64  slice_ticks      = 0;

/* pipe: single global ring buffer */
static u8  pipe_buf[PIPE_CAP];
static u32 pipe_head, pipe_tail;

/* user heap break (BRK), inside the demand-paging window */
static u64 user_brk = USER_GROW_BASE;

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
    for (int i = 1; i < TASK_MAX; i++) {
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

/* Turn the dying task into a zombie: kernel stack goes back to the
 * heap (safe to run ON its own kernel stack: kfree only touches block
 * headers below the payload, and nothing can allocate before the stack
 * switch / trampoline — single CPU, IF=0), exit code is kept for WAIT.
 * Zombie children are reaped right away; running ones re-parent to
 * their grandparent. */
static void zombify(int me, i64 code)
{
    kfree((void *)(tasks[me].ksp_top - KSTACK_SIZE));
    tasks[me].alive = 0;
    tasks[me].zombie = 1;
    tasks[me].exit_code = code;
    tasks[me].ksp = 0;
    tasks[me].kill_pending = 0;
    /* ksp_top stays nonzero: the slot is held until WAIT reaps it */

    for (int i = 0; i < TASK_MAX; i++) {
        if (i == me || tasks[i].ksp_top == 0)
            continue;
        if (tasks[i].parent != me)
            continue;
        if (tasks[i].zombie) {          /* predeceased child: reap */
            tasks[i].ksp_top = 0;
            tasks[i].user_stack_top = 0;
            tasks[i].zombie = 0;
            tasks[i].parent = -1;
        } else if (tasks[i].alive) {    /* orphan: re-parent */
            tasks[i].parent = tasks[me].parent;
        }
    }
}

static void clear_slot(int i)
{
    tasks[i].ksp_top = 0;
    tasks[i].user_stack_top = 0;
    tasks[i].alive = 0;
    tasks[i].zombie = 0;
    tasks[i].parent = -1;
    tasks[i].kill_pending = 0;
}

/* Zombify the current task, then switch to the next one; when nothing
 * is left, tear the scheduler down and trampoline back to the shell
 * (or the bg poll loop). Runs on the RSP0 stack with IF=0. */
static void task_finish(i64 code)
{
    int me = current;
    zombify(me, code);

    int next = pick_next(me);
    if (next >= 0)
        switch_to(next);                /* noreturn */

    scheduler_active = 0;
    bg_mode = 0;
    current = -1;
    user_exit_trampoline();             /* noreturn: back to shell */
}

/* Current task finished (EXIT syscall or ring-3 crash). */
void task_current_done(i64 code)
{
    if (!scheduler_active || current < 0)
        user_exit_trampoline();         /* noreturn: single-run path */
    task_finish(code);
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

    /* KILL: the target dies at its first ring-3 tick after the syscall */
    if (tasks[current].kill_pending) {
        console_puts("\n*** task ");
        console_puthex((u64)current);
        console_puts(": killed by signal (XHG_SIGKILL)\n");
        task_finish(XHG_EXIT_SIGNALED);         /* noreturn */
    }

    slice_ticks++;
    if (slice_ticks < QUANTUM_TICKS)
        return;

    int next = pick_next(current);
    if (next >= 0) {
        tasks[current].ksp = (u64)frame;        /* park the live frame */
        switch_to(next);                        /* noreturn */
    }

    /* background mode: hand the CPU back to the parked shell poll loop */
    if (bg_mode) {
        tasks[current].ksp = (u64)frame;
        shell_resume_asm();                     /* noreturn */
    }
    /* alone and not in bg mode: keep running */
}

/* in user_asm.S: abandon the IRQ frame, resume the parked shell loop */
void shell_resume_asm(void);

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
    child->zombie = 0;
    child->kill_pending = 0;
    child->parent = current;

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

/* WAIT: reap a zombie child. pid >= 0 targets that exact slot; pid < 0
 * reaps any zombie child of the caller. Non-blocking: returns -1 when
 * nothing to reap (the demo polls). Return packs child id in the high
 * 32 bits and exit code in the low 32. */
i64 task_wait(i64 pid)
{
    if (!scheduler_active || current < 0)
        return -1;

    for (int i = 0; i < TASK_MAX; i++) {
        if (!tasks[i].zombie || tasks[i].parent != current)
            continue;
        if (pid >= 0 && (u64)pid != (u64)i)
            continue;

        i64 code = tasks[i].exit_code;
        clear_slot(i);
        return ((i64)i << 32) | (u64)(u32)(i32)code;
    }
    return -1;                                  /* nothing to reap yet */
}

/* KILL: async terminate. The target dies at its next ring-3 timer tick
 * (kernel-mode code is never interrupted mid-flight; a task blocked in
 * a kernel hlt loop would not wake — not used by the demos). */
i64 task_kill(i64 pid)
{
    if (!scheduler_active || current < 0)
        return -1;
    if (pid < 0 || pid >= TASK_MAX || pid == current)
        return -1;
    if (!tasks[pid].alive || tasks[pid].kill_pending)
        return -1;

    tasks[pid].kill_pending = 1;
    return 0;
}

/* BRK: user heap break inside the grow window. req == 0 queries;
 * growing moves the break (pages materialize via demand paging);
 * shrinking is ignored. Returns the (new) break. */
u64 task_brk(u64 req)
{
    if (req != 0 && req > user_brk && req < USER_GROW_END)
        user_brk = req;
    return user_brk;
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

/* Build slot 0 with a synthetic IRQ frame at the stack bottom. */
static void task_launch_slot0(u64 entry)
{
    u8 *kstack = kmalloc(KSTACK_SIZE);
    if (kstack == 0) {
        console_puts("tasks: kernel heap exhausted\n");
        user_exit_trampoline();             /* noreturn: nothing to run */
    }
    tasks[0].ksp_top = (u64)kstack + KSTACK_SIZE;
    tasks[0].user_stack_top = USER_STACK_BASE;
    tasks[0].alive = 1;
    tasks[0].zombie = 0;
    tasks[0].kill_pending = 0;
    tasks[0].parent = -1;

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
}

/* Launch the initial task (slot 0). The demo program forks the rest.
 * Called from the tasks_go wrapper, which has already parked the shell
 * stack — when every task is done, task_current_done() trampolines
 * straight back to cmd_tasks. */
void tasks_start(u64 entry)
{
    for (int i = 0; i < TASK_MAX; i++)          /* fresh table each run */
        clear_slot(i);
    bg_mode = 0;
    task_launch_slot0(entry);
    scheduler_active = 1;
    switch_to(0);                               /* noreturn into task 0 */
}

/* Background launch: same table + slot 0, but the timer tick hands the
 * CPU back to the parked shell poll loop every quantum. */
void tasks_start_bg(u64 entry)
{
    for (int i = 0; i < TASK_MAX; i++)
        clear_slot(i);
    bg_mode = 1;
    task_launch_slot0(entry);
    scheduler_active = 1;
    switch_to(0);                               /* noreturn into task 0 */
}

/* Switch back to the (single) background task. Noreturn: the tick
 * trampolines to the shell poll loop, task exit trampolines for good. */
void tasks_resume(void)
{
    for (int i = 0; i < TASK_MAX; i++) {
        if (tasks[i].alive) {
            switch_to(i);                       /* noreturn */
        }
    }
    /* nothing alive: the caller's loop checks task_bg_active() first */
    user_exit_trampoline();                     /* noreturn */
}

int task_bg_active(void)
{
    return scheduler_active && bg_mode;
}
