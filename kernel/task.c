/* XHG Turbo X V0.11 — dynamic tasks: fork, pipes, priorities, alarms
 * (lingguang rewrite). On top of V0.10's signals/blocking pipe/ramfs:
 *
 *   - Multiple pipes: a 4-entry pipe table (pipe 0 = the old global
 *     pipe, always valid; 1..3 allocated via PIPE_NEW). PIPE_PUT/GET
 *     are the non-blocking pair, PIPE_GB blocks like PIPE_RB, PIPE_DEL
 *     frees a pipe and wakes its parked readers (they retry and see
 *     -1). Tasks park per-pipe (blocked_pipe), so a write only wakes
 *     the readers of that pipe. V0.23: PIPE_WB is the blocking write
 *     — a full pipe parks the writer, and a read wakes it (symmetry
 *     with the V0.10 blocking read).
 *   - Priorities: NICE sets prio 0..3 (3 = highest). pick_next picks
 *     the highest-prio runnable task (ties rotate in slot order), and
 *     the timer tick only preempts when the best candidate is at least
 *     as important as the runner. fork inherits the parent's prio.
 *   - Alarms: ALARM(delay, sig) arms a one-shot timer; at the target
 *     tick the task's ring-3 tick delivers the signal like SIGNAL
 *     (handler required, else the task dies). delay 0 cancels.
 *   - argv launch: slot 0 is born with RDI=argc, RSI=argv and RSP
 *     pointing at a caller-built argument block on the user stack.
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
#define PIPE_COUNT      16          /* V0.43: pipe 0 = legacy global pipe */
/* V0.32: pipes 1..3 keep their static 256-byte buffers; pipes 4..7 are
 * "big pipes" whose ring buffer is kmalloc'd at creation time (the
 * caller picks the capacity, up to 64 KB). */
#define PIPE_BIG_FIRST  8           /* V0.43: small 1..7, big 8..15 */
#define PIPE_BIG_MIN    2
#define PIPE_BIG_MAX    65536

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
    /* V0.24: pending-signal FIFO (was the single pending_sig slot) */
    i32  sigq[XHG_SIGQ_LEN];    /* 0 = empty, else 1..XHG_SIG_MAX */
    int  sigq_head;             /* index of the oldest pending signal */
    int  sigq_count;            /* queued signals */
    u64  sched_count;           /* V0.25: times picked by the scheduler */
    u64  run_ticks;             /* V0.25: timer ticks spent running */
    int  in_handler;      /* running a handler: no nested delivery */
    u64  sigframe[FRAME_QWORDS]; /* interrupted frame, kept for SIGRET */
    int  blocked_pipe;    /* -1 = running, else parked on this pipe */
    /* V0.11: alarm + priority */
    i64  alarm_at;        /* tick the alarm fires at, 0 = disarmed */
    i32  alarm_sig;       /* signal to deliver then */
    u8   prio;            /* 0..3, 3 = highest */
};

static struct task tasks[TASK_MAX];
static int  current          = -1;
static int  scheduler_active = 0;
static int  bg_mode          = 0;   /* shell parked in the poll loop */
static u64  slice_ticks      = 0;

/* pipe table: pipe 0 is the legacy global pipe and is always valid.
 * V0.32: the ring buffer is behind a pointer — small pipes (0..3) point
 * at static storage, big pipes (4..7) at a kmalloc'd block. `cap` is
 * the buffer size in bytes; the usable capacity is cap-1 (one slot is
 * sacrificed to tell full from empty, as before). */
struct pipe {
    u8  used;
    u32 head, tail;
    u32 cap;              /* buffer size; usable = cap - 1 */
    u8 *buf;
    /* V0.44: write-end refcount. Creation counts as one write end
     * (the creator's), so nothing changes until someone calls
     * PIPE_WCLOSE. When the count reaches 0, an empty pipe reads 0
     * (EOF) instead of parking forever — classic pipe semantics. */
    u32 wopen;
};
static u8 pipe_small_buf[PIPE_BIG_FIRST][PIPE_CAP];
static struct pipe pipes[PIPE_COUNT] = {
    { .used = 1, .cap = PIPE_CAP, .buf = pipe_small_buf[0], .wopen = 1 }
};

/* V0.32: fresh pipe table for every tasks/runbg run — big-pipe blocks
 * from a previous run are freed, small pipes rebind their static buf. */
static void pipes_reset(void)
{
    for (int i = 0; i < PIPE_COUNT; i++) {
        if (i >= PIPE_BIG_FIRST && pipes[i].used && pipes[i].buf)
            kfree(pipes[i].buf);
        pipes[i].used = (i == 0);
        pipes[i].head = 0;
        pipes[i].tail = 0;
        pipes[i].wopen = (i == 0) ? 1u : 0u;   /* V0.44 */
        if (i < PIPE_BIG_FIRST) {
            pipes[i].cap = PIPE_CAP;
            pipes[i].buf = pipe_small_buf[i];
        } else {
            pipes[i].cap = 0;
            pipes[i].buf = 0;
        }
    }
}

static int pipe_valid(i64 id)
{
    return id >= 0 && id < PIPE_COUNT &&
           (id == 0 || pipes[id].used);
}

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

/* V0.11: highest prio wins; ties rotate in slot order after `from`.
 * Blocked tasks (parked on a pipe) are skipped. */
static int pick_next(int from)
{
    for (int p = 3; p >= 0; p--) {
        for (int i = 1; i < TASK_MAX; i++) {
            int n = (from + i) % TASK_MAX;
            if (tasks[n].alive && tasks[n].blocked_pipe < 0 &&
                tasks[n].prio == p)
                return n;
        }
    }
    return -1;
}

/* Switch to task n: arm RSP0 for its next ring3->ring0 entry, then
 * iretq out of its saved/synthetic frame. Never returns. */
static void __attribute__((noreturn)) switch_to(int n)
{
    current = n;
    tasks[n].sched_count++;              /* V0.25: picked again */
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
/* ---- V0.24: pending-signal FIFO ---- */

/* Clear the queue (task birth, reaping, slot reuse). */
static void sigq_reset(struct task *t)
{
    for (int i = 0; i < XHG_SIGQ_LEN; i++)
        t->sigq[i] = 0;
    t->sigq_head = 0;
    t->sigq_count = 0;
}

/* Queue sig for later delivery. A repeat of an already-queued signal
 * collapses into the pending one (standard-signal semantics) and
 * still reports success; returns -1 only when the queue is full. */
static int sigq_push(struct task *t, int sig)
{
    for (int i = 0; i < XHG_SIGQ_LEN; i++)
        if (t->sigq[i] == sig)
            return 0;
    if (t->sigq_count == XHG_SIGQ_LEN)
        return -1;
    t->sigq[(t->sigq_head + t->sigq_count) % XHG_SIGQ_LEN] = (i32)sig;
    t->sigq_count++;
    return 0;
}

/* Dequeue the oldest pending signal; 0 when the queue is empty. */
static int sigq_pop(struct task *t)
{
    if (t->sigq_count == 0)
        return 0;
    int sig = t->sigq[t->sigq_head];
    t->sigq[t->sigq_head] = 0;
    t->sigq_head = (t->sigq_head + 1) % XHG_SIGQ_LEN;
    t->sigq_count--;
    return sig;
}

/* V0.25: scheduler statistics for the calling task. Returns the
 * number of times this task was picked; when out is non-NULL it also
 * receives the timer ticks this task has spent running. */
i64 task_schedstat(u64 *out)
{
    if (out != 0)
        *out = tasks[current].run_ticks;
    return (i64)tasks[current].sched_count;
}

static void zombify(int me, i64 code)
{
    kfree((void *)(tasks[me].ksp_top - KSTACK_SIZE));
    tasks[me].alive = 0;
    tasks[me].zombie = 1;
    tasks[me].exit_code = code;
    tasks[me].ksp = 0;
    tasks[me].kill_pending = 0;
    sigq_reset(&tasks[me]);
    tasks[me].in_handler = 0;
    tasks[me].blocked_pipe = -1;
    tasks[me].alarm_at = 0;
    tasks[me].alarm_sig = 0;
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
    sigq_reset(&tasks[i]);
    tasks[i].sched_count = 0;
    tasks[i].run_ticks = 0;
    tasks[i].in_handler = 0;
    tasks[i].blocked_pipe = -1;
    tasks[i].alarm_at = 0;
    tasks[i].alarm_sig = 0;
    tasks[i].prio = 0;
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
        if (tasks[i].alive && tasks[i].blocked_pipe >= 0) {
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

    /* V0.11: alarm check, before signal delivery. A fired alarm with
     * a handler becomes a queued signal (V0.24 FIFO); without a
     * handler the task dies like an unhandled SIGNAL. */
    if (tasks[current].alarm_sig > 0 &&
        xhg_ticks >= (u64)tasks[current].alarm_at) {
        int asig = tasks[current].alarm_sig;
        tasks[current].alarm_sig = 0;
        tasks[current].alarm_at = 0;
        if (tasks[current].handlers[asig - 1] != 0) {
            sigq_push(&tasks[current], asig);   /* full queue: lost */
        } else {
            console_puts("\n*** task ");
            console_puthex((u64)current);
            console_puts(": alarm signal ");
            console_puthex((u64)asig);
            console_puts(" without a handler - killed\n");
            task_finish(XHG_EXIT_SIGNALED);         /* noreturn */
        }
    }

    /* V0.10: deliver a pending signal before anything else. Only
     * ring-3 frames get a handler jump, and never while one is
     * already running (SIGRET unwinds it first). V0.24: one signal
     * pops per tick from the FIFO, oldest first. */
    if (!tasks[current].in_handler) {
        int sig = sigq_pop(&tasks[current]);
        if (sig > 0) {
            u64 handler = tasks[current].handlers[sig - 1];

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
    }

    /* KILL: the target dies at its first ring-3 tick after the syscall */
    if (tasks[current].kill_pending) {
        console_puts("\n*** task ");
        console_puthex((u64)current);
        console_puts(": killed by signal (XHG_SIGKILL)\n");
        task_finish(XHG_EXIT_SIGNALED);         /* noreturn */
    }

    tasks[current].run_ticks++;          /* V0.25: one tick on CPU */
    slice_ticks++;
    if (slice_ticks < QUANTUM_TICKS)
        return;

    int next = pick_next(current);
    /* V0.11: preemption is priority-aware — only switch when the best
     * candidate is at least as important as the runner. */
    if (next >= 0 && tasks[next].prio >= tasks[current].prio) {
        tasks[current].ksp = (u64)frame;        /* park the live frame */
        switch_to(next);                        /* noreturn */
    }

    /* background mode: hand the CPU back to the parked shell poll loop */
    if (bg_mode) {
        tasks[current].ksp = (u64)frame;
        shell_resume_asm();                     /* noreturn */
    }
    /* alone (or outranked) and not in bg mode: keep running */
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
    sigq_reset(child);
    child->sched_count = 0;
    child->run_ticks = 0;
    child->in_handler = 0;
    child->blocked_pipe = -1;
    child->alarm_at = 0;
    child->alarm_sig = 0;
    child->prio = parent->prio;   /* V0.11: priority is inherited */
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
    /* V0.24: queue the signal. A repeat of an already-pending signal
     * collapses (success); -1 only when the FIFO is full. */
    return sigq_push(&tasks[pid], (int)sig);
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

/* ---- V0.11: alarm + priority ---- */

/* ALARM(delay, sig): arm a one-shot alarm for the caller. At the
 * target tick the timer hook delivers `sig` like SIGNAL (handler
 * required, else the task dies). delay == 0 cancels a pending alarm. */
i64 task_alarm(i64 delay, i64 sig)
{
    if (!scheduler_active || current < 0)
        return -1;
    if (delay != 0 && (sig < 1 || sig > XHG_SIG_MAX))
        return -1;
    if (delay == 0) {
        tasks[current].alarm_at = 0;
        tasks[current].alarm_sig = 0;
        return 0;
    }
    tasks[current].alarm_at = (i64)xhg_ticks + delay;
    tasks[current].alarm_sig = (i32)sig;
    return 0;
}

/* NICE(prio): set the caller's priority, 0..3 with 3 = highest. */
i64 task_nice(i64 prio)
{
    if (!scheduler_active || current < 0)
        return -1;
    if (prio < 0 || prio > 3)
        return -1;
    tasks[current].prio = (u8)prio;
    return 0;
}

/* ---- V0.10: blocking pipe read ---- */

/* Park the current task until a write to pipe `pipe_id` wakes it. The
 * caller's syscall frame (20 qwords at the top of RSP0) is rebuilt as
 * an IRQ frame further down the kernel stack with RAX = ERESTART, so
 * the task resumes in ring 3 right after the int $0x80 and the user
 * wrapper retries. Returns -1 only when blocking is pointless (no
 * other task could ever wake us); a successful park never returns. */
i64 task_block_current(u64 *syscall_frame, int pipe_id)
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
    tasks[current].blocked_pipe = pipe_id;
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

/* ---- pipes: 8-entry table, pipe 0 = legacy global pipe ---- */

/* V0.11: allocate a small pipe (ids 1..3). -1 when the table is full. */
i64 pipe_new(void)
{
    for (int i = 1; i < PIPE_BIG_FIRST; i++) {
        if (!pipes[i].used) {
            pipes[i].used = 1;
            pipes[i].head = 0;
            pipes[i].tail = 0;
            pipes[i].cap = PIPE_CAP;
            pipes[i].buf = pipe_small_buf[i];
            pipes[i].wopen = 1;                /* V0.44: creator holds one */
            return (i64)i;
        }
    }
    return -1;
}

/* V0.32: allocate a big pipe (ids 4..7) with a kmalloc'd ring buffer.
 * `cap_req` is the buffer size in bytes (usable = cap_req - 1); it is
 * clamped to [PIPE_BIG_MIN, PIPE_BIG_MAX]. -1 on a bad size, a full
 * table or heap exhaustion. */
i64 pipe_big(i64 cap_req)
{
    if (cap_req < PIPE_BIG_MIN || cap_req > PIPE_BIG_MAX)
        return -1;
    for (int i = PIPE_BIG_FIRST; i < PIPE_COUNT; i++) {
        if (pipes[i].used)
            continue;
        u8 *buf = kmalloc((u64)cap_req);
        if (buf == 0)
            return -1;                 /* heap exhausted */
        pipes[i].used = 1;
        pipes[i].head = 0;
        pipes[i].tail = 0;
        pipes[i].cap = (u32)cap_req;
        pipes[i].buf = buf;
        pipes[i].wopen = 1;                /* V0.44: creator holds one */
        return (i64)i;
    }
    return -1;                         /* no free big slot */
}

/* V0.11: free a pipe (1..7 only) and wake its parked readers — they
 * retry the syscall and see -1 from the now-invalid id. Big pipes
 * also release their heap block (V0.32). */
i64 pipe_del(i64 id)
{
    if (id <= 0 || id >= PIPE_COUNT || !pipes[id].used)
        return -1;
    pipes[id].used = 0;
    pipes[id].head = 0;
    pipes[id].tail = 0;
    pipes[id].wopen = 0;
    if (id >= PIPE_BIG_FIRST && pipes[id].buf) {
        kfree(pipes[id].buf);
        pipes[id].buf = 0;
        pipes[id].cap = 0;
    }
    for (int i = 0; i < TASK_MAX; i++)
        if (tasks[i].alive && tasks[i].blocked_pipe == (int)id)
            tasks[i].blocked_pipe = -1;
    return 0;
}

/* ---- V0.44: pipe write-end tracking / EOF semantics ---- */

/* Attach another write end to pipe id (the creator already holds one).
 * Returns the new refcount, -1 on an invalid id. Pipe 0 is the legacy
 * global pipe and has no endpoint management. */
i64 pipe_wopen(i64 id)
{
    if (id <= 0 || id >= PIPE_COUNT || !pipes[id].used)
        return -1;
    return (i64)++pipes[id].wopen;
}

/* Detach one write end. When the count hits 0, parked readers wake and
 * (after draining any buffered data) see EOF: an empty pipe reads 0
 * instead of parking. Returns the remaining refcount, -1 on an invalid
 * id or when the count is already 0. Pipe 0 is excluded as above. */
i64 pipe_wclose(i64 id)
{
    if (id <= 0 || id >= PIPE_COUNT || !pipes[id].used)
        return -1;
    if (pipes[id].wopen == 0)
        return -1;
    pipes[id].wopen--;
    if (pipes[id].wopen == 0)
        for (int i = 0; i < TASK_MAX; i++)
            if (tasks[i].alive && tasks[i].blocked_pipe == (int)id)
                tasks[i].blocked_pipe = -1;   /* retry sees EOF */
    return (i64)pipes[id].wopen;
}

/* 1 while at least one write end is open; 0 means a read on an empty
 * pipe must return EOF (0) rather than block. */
int pipe_write_open(i64 id)
{
    if (!pipe_valid(id))
        return 1;                     /* invalid ids error out elsewhere */
    return pipes[id].wopen != 0;
}

/* Write into pipe id; wakes only that pipe's parked readers.
 * Returns bytes written, -1 on an invalid id. */
i64 pipe_put(i64 id, const u8 *buf, u64 len)
{
    if (!pipe_valid(id))
        return -1;
    struct pipe *p = &pipes[id];
    u64 n = 0;
    while (n < len) {
        u32 next = p->head + 1;               /* V0.43: wrap check, no % */
        if (next >= p->cap)
            next = 0;
        if (next == p->tail)
            break;                            /* full */
        p->buf[p->head] = buf[n++];
        p->head = next;
    }
    for (int i = 0; i < TASK_MAX; i++)
        if (tasks[i].alive && tasks[i].blocked_pipe == (int)id)
            tasks[i].blocked_pipe = -1;
    return (i64)n;
}

/* Non-blocking read from pipe id. Returns bytes read, -1 on an
 * invalid id, 0 when empty. Wakes tasks parked on a full-pipe
 * PIPE_WB write (V0.23): freed space lets their restarted syscall
 * make progress. */
i64 pipe_read_from(i64 id, u8 *buf, u64 len)
{
    if (!pipe_valid(id))
        return -1;
    struct pipe *p = &pipes[id];
    u64 n = 0;
    while (n < len && p->tail != p->head) {
        buf[n++] = p->buf[p->tail];
        u32 next = p->tail + 1;               /* V0.43: wrap check, no % */
        p->tail = (next >= p->cap) ? 0 : next;
    }
    if (n > 0)
        for (int i = 0; i < TASK_MAX; i++)
            if (tasks[i].alive && tasks[i].blocked_pipe == (int)id)
                tasks[i].blocked_pipe = -1;
    return (i64)n;
}

i64 pipe_get(i64 id, u8 *buf, u64 len)
{
    return pipe_read_from(id, buf, len);
}

/* legacy global pipe (id 0) wrappers */
u64 pipe_write(const u8 *buf, u64 len)
{
    return (u64)pipe_put(0, buf, len);
}

u64 pipe_read(u8 *buf, u64 len)
{
    return (u64)pipe_read_from(0, buf, len);
}

/* Build slot 0 with a synthetic IRQ frame at the stack bottom.
 * V0.11: the frame carries the launch ABI — RDI=argc, RSI=argv,
 * RSP=rsp (an argument block the shell built on the user stack). */
static void task_launch_slot0(u64 entry, u64 rsp, u64 argc, u64 argv)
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
    sigq_reset(&tasks[0]);
    tasks[0].sched_count = 0;
    tasks[0].run_ticks = 0;
    tasks[0].in_handler = 0;
    tasks[0].blocked_pipe = -1;
    tasks[0].alarm_at = 0;
    tasks[0].alarm_sig = 0;
    tasks[0].prio = 0;
    for (int s = 0; s < XHG_SIG_MAX; s++)
        tasks[0].handlers[s] = 0;

    /* synthetic IRQ frame at the stack bottom, 16-byte aligned */
    u64 *f = (u64 *)((tasks[0].ksp_top - FRAME_BYTES) & ~15ull);
    for (int q = 0; q < FRAME_QWORDS; q++)
        f[q] = 0;
    f[0]  = 0;                              /* vector */
    f[10] = argc;                           /* RDI = argc */
    f[11] = argv;                           /* RSI = argv */
    f[16] = entry;                          /* RIP */
    f[17] = 0x23;                           /* CS: user code */
    f[18] = 0x202;                          /* RFLAGS: IF | reserved */
    f[19] = rsp;                            /* RSP: argument block */
    f[20] = 0x1B;                           /* SS: user data */
    tasks[0].ksp = (u64)f;
}

/* Launch the initial task (slot 0). The demo program forks the rest.
 * Called from the tasks_go_argv wrapper, which has already parked the
 * shell stack — when every task is done, task_current_done()
 * trampolines straight back to cmd_tasks. */
void tasks_start_argv(u64 entry, u64 rsp, u64 argc, u64 argv)
{
    for (int i = 0; i < TASK_MAX; i++)          /* fresh table each run */
        clear_slot(i);
    pipes_reset();                              /* V0.32: fresh pipes too */
    bg_mode = 0;
    task_launch_slot0(entry, rsp, argc, argv);
    scheduler_active = 1;
    switch_to(0);                               /* noreturn into task 0 */
}

/* Background launch: same table + slot 0, but the timer tick hands the
 * CPU back to the parked shell poll loop every quantum. */
void tasks_start_bg_argv(u64 entry, u64 rsp, u64 argc, u64 argv)
{
    for (int i = 0; i < TASK_MAX; i++)
        clear_slot(i);
    pipes_reset();                              /* V0.32: fresh pipes too */
    bg_mode = 1;
    task_launch_slot0(entry, rsp, argc, argv);
    scheduler_active = 1;
    switch_to(0);                               /* noreturn into task 0 */
}

/* Switch back to the highest-priority background task. Noreturn: the
 * tick trampolines to the shell poll loop, task exit trampolines for
 * good. */
void tasks_resume(void)
{
    for (int p = 3; p >= 0; p--) {
        for (int i = 0; i < TASK_MAX; i++) {
            if (tasks[i].alive && tasks[i].prio == p)
                switch_to(i);                   /* noreturn */
        }
    }
    /* nothing alive: the caller's loop checks task_bg_active() first */
    user_exit_trampoline();                     /* noreturn */
}

int task_bg_active(void)
{
    return scheduler_active && bg_mode;
}
