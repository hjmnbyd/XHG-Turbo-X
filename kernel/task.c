/* XHG Turbo X V0.10 — dynamic tasks: fork, pipe IPC, scheduler
 * (lingguang rewrite). Extends V0.9's wait/kill/brk/background with:
 *
 *   - SIGNAL/SIGRET: user-space signal handlers. SIGNAL(pid, sig)
 *     marks a pending signal; the target's next ring-3 timer tick
 *     saves its whole trapframe into the task struct and jumps into
 *     the registered handler (RIP=handler, RDI=sig). SIGRET restores
 *     the saved frame — the interrupted code never notices. A signal
 *     without a handler terminates the task like KILL.
 *   - PIPE_RB: blocking pipe read. An empty pipe parks the caller on
 *     its kernel stack with RAX=ERESTART; pipe_write wakes every
 *     parked reader, which retries the syscall and gets the data.
 *     pick_next skips parked tasks, so a blocked reader costs nothing.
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
    /* V0.10: signals + blocking */
    u64  handlers[XHG_SIG_MAX]; /* 0 = none, else handler address */
    i32  pending_sig;     /* -1 = none, else 1..XHG_SIG_MAX */
    int  in_handler;      /* running a handler: no nested delivery */
    u64  sigframe[FRAME_QWORDS]; /* interrupted frame, kept for SIGRET */
    int  blocked;         /* parked in PIPE_RB, skipped by pick_next */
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

/* in user_asm.S: abandon the IRQ frame, resume the parked shell loop */
void shell_resume_asm(void) __attribute__((noreturn));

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
        if (tasks[n].alive && !tasks[n].blocked)
            return n;
    }
    return -1;
}

/* Switch to task n: arm RSP0 for its next ring3->ring0 entry, then
 * iretq out of its saved/synthetic frame. Never returns. */
static void __attribute__((noreturn)) switch_to(int n)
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
    tasks[me].pending_sig = -1;
    tasks[me].in_handler = 0;
    tasks[me].blocked = 0;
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
    tasks[i].pending_sig = -1;
    tasks[i].in_handler = 0;
    tasks[i].blocked = 0;
    for (int s = 0; s < XHG_SIG_MAX; s++)
        tasks[i].handlers[s] = 0;
}

/* Zombify the current task, then switch to the next one; when nothing
 * is left, tear the scheduler down and trampoline back to the shell
 * (or the bg poll loop). Runs on the RSP0 stack with IF=0. */
static void __attribute__((noreturn)) task_finish(i64 code)
{
    int me = current;
    zombify(me, code);

    int next = pick_next(me);
    if (next >= 0)
        switch_to(next);                /* noreturn */

    /* Nothing runnable left: any still-blocked readers can never be
     * woken again — free their stacks and drop the slots. */
    for (int i = 0; i < TASK_MAX; i++) {
        if (tasks[i].alive && tasks[i].blocked) {
            kfree((void *)(tasks[i].ksp_top - KSTACK_SIZE));
            clear_slot(i);
        }
    }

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

    /* V0.10: deliver a pending signal before anything else. Only
     * ring-3 frames get a handler jump, and never while one is
     * already running (SIGRET unwinds it first). */
    if (!tasks[current].in_handler && tasks[current].pending_sig > 0) {
        int sig = tasks[current].pending_sig;
        u64 handler = tasks[current].handlers[sig - 1];
        tasks[current].pending_sig = -1;

        if (handler != 0) {
            for (int q = 0; q < FRAME_QWORDS; q++)
                tasks[current].sigframe[q] = frame[q];
            tasks[current].in_handler = 1;
            frame[16] = handler;                    /* RIP = handler */
            frame[10] = (u64)sig;                   /* RDI = signal */
            frame[19] = (frame[19] - 128) & ~15ull; /* pad below RSP */
        } else {
            console_puts("\n*** task ");
            console_puthex((u64)current);
            console_puts(": signal ");
            console_puthex((u64)sig);
            console_puts(" without a handler - killed\n");
            task_finish(XHG_EXIT_SIGNALED);         /* noreturn */
        }
    }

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
    child->pending_sig = -1;
    child->in_handler = 0;
    child->blocked = 0;
    for (int s = 0; s < XHG_SIG_MAX; s++)
        child->handlers[s] = 0;   /* handlers are not inherited */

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

/* ---- V0.10: user-space signal handlers ---- */

/* Register a handler for signal sig on the CALLER (self-registration
 * only; handler must be a ring-3 address). handler == 0 unregisters. */
i64 task_sigaction(i64 sig, u64 handler)
{
    if (!scheduler_active || current < 0)
        return -1;
    if (sig < 1 || sig > XHG_SIG_MAX)
        return -1;
    if (handler != 0 &&
        (handler < 0x02000000ull || handler >= 0x02400000ull))
        return -1;                       /* not a user address */

    tasks[current].handlers[sig - 1] = handler;
    return 0;
}

/* Raise signal sig on pid. With a handler registered it becomes
 * pending (delivered at the target's next ring-3 tick); without one
 * the target dies like KILL. Unlike KILL, raising on yourself is
 * allowed — that is how the demo triggers its own handler. */
i64 task_signal(i64 pid, i64 sig)
{
    if (!scheduler_active || current < 0)
        return -1;
    if (pid < 0 || pid >= TASK_MAX || !tasks[pid].alive)
        return -1;
    if (sig < 1 || sig > XHG_SIG_MAX)
        return -1;

    if (tasks[pid].handlers[sig - 1] == 0) {
        if (pid == current)              /* no handler, self: die now */
            task_finish(XHG_EXIT_SIGNALED);   /* noreturn */
        tasks[pid].kill_pending = 1;
        return 0;
    }
    if (tasks[pid].pending_sig > 0)
        return -1;                       /* one pending signal at a time */
    tasks[pid].pending_sig = (i32)sig;
    return 0;
}

/* SIGRET: leave the handler, restore the interrupted frame. Noreturn;
 * runs on the RSP0 stack with IF=0 (inside the syscall gate). */
void task_sigret(void)
{
    if (!scheduler_active || current < 0)
        user_exit_trampoline();          /* noreturn: stray SIGRET */
    tasks[current].in_handler = 0;
    task_switch_asm((u64)&tasks[current].sigframe[0]);   /* noreturn */
}

/* ---- V0.10: blocking pipe read ---- */

/* Park the current task until pipe_write wakes it. The caller's
 * syscall frame (20 qwords at the top of RSP0) is rebuilt as an IRQ
 * frame further down the kernel stack with RAX = ERESTART, so the
 * task resumes in ring 3 right after the int $0x80 and the user
 * wrapper retries. Returns -1 only when blocking is pointless (no
 * other task could ever wake us); a successful park never returns. */
i64 task_block_current(u64 *syscall_frame)
{
    if (!scheduler_active || current < 0)
        return -1;
    if (pick_next(current) < 0)
        return -1;                       /* nobody to switch to */

    /* snapshot the syscall frame first: the parked frame lands below
     * the live kernel stack (stub frame + handler locals), so the
     * writes must not touch anything still in use */
    u64 snap[20];
    for (int q = 0; q < 20; q++)
        snap[q] = syscall_frame[q];

    /* park 1 KiB below the stack top: the live syscall path (stub
     * frame + syscall_int_handler + this function's own locals) sits
     * in the top ~300 bytes, and switch_to below it never returns */
    u64 *f = (u64 *)((tasks[current].ksp_top - 1024) & ~15ull);
    for (int q = 0; q < FRAME_QWORDS; q++)
        f[q] = 0;
    for (int q = 0; q < 15; q++)
        f[1 + q] = snap[q];
    f[0]  = 0;                           /* vector */
    f[15] = (u64)(i64)XHG_ERESTART;      /* RAX: restart the syscall */
    f[16] = snap[15];                    /* RIP */
    f[17] = snap[16];                    /* CS */
    f[18] = snap[17];                    /* RFLAGS */
    f[19] = snap[18];                    /* RSP */
    f[20] = snap[19];                    /* SS */

    tasks[current].ksp = (u64)f;
    tasks[current].blocked = 1;
    switch_to(pick_next(current));       /* noreturn */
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
    /* V0.10: wake every reader parked in PIPE_RB — each one retries
     * the syscall on resume and sees the fresh bytes. */
    for (int i = 0; i < TASK_MAX; i++)
        if (tasks[i].alive && tasks[i].blocked)
            tasks[i].blocked = 0;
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
    tasks[0].pending_sig = -1;
    tasks[0].in_handler = 0;
    tasks[0].blocked = 0;
    for (int s = 0; s < XHG_SIG_MAX; s++)
        tasks[0].handlers[s] = 0;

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
