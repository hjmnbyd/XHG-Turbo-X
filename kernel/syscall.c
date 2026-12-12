/* XHG Turbo X V0.9 — native XHG64 system calls (lingguang rewrite).
 * Deliberately not Linux numbers: this tree has no compatibility layer.
 * V0.9: WAIT (zombie reaping), KILL (async terminate), BRK (user heap).
 * EXIT from ring 3 unwinds back onto the kernel stack via the exit
 * trampoline; EXIT from kernel side stays a halt.
 */
#include "xhg.h"

static u64 syscall_dispatch(u64 nr, u64 a1, u64 a2)
{
    switch (nr) {
    case XHG_SYS_WRITE:
        return console_write((const char *)a1, a2);
    case XHG_SYS_VERSION:
        return ((u64)XHG_VERSION_MAJOR << 32) | XHG_VERSION_MINOR;
    case XHG_SYS_YIELD:
        /* hlt with IF=0 never wakes: open the window around it */
        asm volatile("sti; hlt; cli");
        return XHG_OK;
    case XHG_SYS_TICKS:
        return xhg_ticks;
    case XHG_SYS_PID:
        return (u64)task_current_id();   /* 0 outside the scheduler */
    case XHG_SYS_PIPE_W:
        return pipe_write((const u8 *)a1, a2);
    case XHG_SYS_PIPE_R:
        return pipe_read((u8 *)a1, a2);
    case XHG_SYS_WAIT:
        return (u64)task_wait((i64)a1);
    case XHG_SYS_KILL:
        return (u64)task_kill((i64)a1);
    case XHG_SYS_BRK:
        return task_brk(a1);
    default:
        return (u64)XHG_ENOSYS;
    }
}

/* ring-3 entry, frame from the syscall stub (no vector push):
 *   [0..14] = r15..rax  (RAX=[14], RDI=[9], RSI=[10], RDX=[11])
 *   [15] = RIP, [16] = CS, [17] = RFLAGS, [18] = RSP, [19] = SS
 * Runs on the RSP0 stack with IF=0 (interrupt gate). */
void syscall_int_handler(u64 *frame)
{
    u64 nr = frame[14];
    u64 a1 = frame[9];
    u64 a2 = frame[10];

    if (nr == XHG_SYS_EXIT) {
        xhg_exit_code = (i32)a1;
        /* V0.7: the task layer owns the unwind — under the scheduler it
         * zombifies the task (exit code kept for WAIT) and switches to
         * the next one; outside it trampolines straight back to the
         * shell. Never returns. */
        task_current_done((i64)a1);
    }
    if (nr == XHG_SYS_FORK) {
        /* FORK needs the whole trapframe: the child is born as a copy
         * of the caller's frame (child RAX = 0, parent RAX = child id). */
        frame[14] = (u64)task_fork(frame);
        return;
    }
    frame[14] = syscall_dispatch(nr, a1, a2);
}

/* kernel-side call (debug/completeness; the shell never uses it) */
u64 xhg_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;

    if (nr == XHG_SYS_EXIT) {
        xhg_exit_code = (i32)a1;
        for (;;)
            asm volatile("hlt");
    }
    return syscall_dispatch(nr, a1, a2);
}
