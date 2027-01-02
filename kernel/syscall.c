/* XHG Turbo X V0.11 — native XHG64 system calls (lingguang rewrite).
 * Deliberately not Linux numbers: this tree has no compatibility layer.
 * V0.11: PIPE_NEW/PUT/GET/GB/DEL (multi-pipe), FDEL (ramfs delete),
 * ALARM (one-shot timer signal), NICE (task priority).
 * EXIT from ring 3 unwinds back onto the kernel stack via the exit
 * trampoline; EXIT from kernel side stays a halt.
 */
#include "xhg.h"

static u64 syscall_dispatch(u64 nr, u64 a1, u64 a2, u64 a3)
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
    case XHG_SYS_SIGNAL:
        /* a3 != 0 registers the handler (self); a3 == 0 raises */
        if (a3 != 0)
            return (u64)task_sigaction((i64)a2, a3);
        return (u64)task_signal((i64)a1, (i64)a2);
    case XHG_SYS_PIPE_RB:
        return (u64)XHG_ENOSYS;          /* handled in the int gate */
    case XHG_SYS_FSAVE:
        return (u64)ramfs_save((const char *)a1, (const u8 *)a2, a3);
    case XHG_SYS_FLOAD:
        return (u64)ramfs_load((const char *)a1, (u8 *)a2, a3);
    case XHG_SYS_FLS:
        ramfs_ls();
        return XHG_OK;
    case XHG_SYS_PIPE_NEW:
        return (u64)pipe_new();
    case XHG_SYS_PIPE_BIG:
        /* V0.32: big pipe with a caller-chosen kmalloc'd ring buffer */
        return (u64)pipe_big((i64)a1);
    case XHG_SYS_PIPE_PUT:
        return (u64)pipe_put((i64)a1, (const u8 *)a2, a3);
    case XHG_SYS_PIPE_GET:
        return (u64)pipe_get((i64)a1, (u8 *)a2, a3);
    case XHG_SYS_PIPE_GB:
        return (u64)XHG_ENOSYS;          /* handled in the int gate */
    case XHG_SYS_PIPE_WB:
        return (u64)XHG_ENOSYS;          /* handled in the int gate */
    case XHG_SYS_PIPE_DEL:
        return (u64)pipe_del((i64)a1);
    case XHG_SYS_PIPE_WOPEN:
        /* V0.44: attach another write end; returns the new refcount */
        return (u64)pipe_wopen((i64)a1);
    case XHG_SYS_PIPE_WCLOSE:
        /* V0.44: detach one write end; returns the remaining count */
        return (u64)pipe_wclose((i64)a1);
    case XHG_SYS_FDEL:
        return (u64)ramfs_del((const char *)a1);
    case XHG_SYS_ALARM:
        return (u64)task_alarm((i64)a1, (i64)a2);
    case XHG_SYS_NICE:
        return (u64)task_nice((i64)a1);
    case XHG_SYS_SCHEDSTAT:
        return (u64)task_schedstat((u64 *)a1);
    case XHG_SYS_FMKDIR:
        return (u64)ramfs_mkdir((const char *)a1);
    case XHG_SYS_FLSBUF:
        return (u64)ramfs_list((const char *)a1, (void *)a2, a3);
    case XHG_SYS_DREAD:
        return (u64)ata_read_sector((u32)a1, (u8 *)a2);
    case XHG_SYS_DWRITE:
        return (u64)ata_write_sector((u32)a1, (const u8 *)a2);
    case XHG_SYS_DREADS:
        /* V0.46: n consecutive sectors in one command */
        return (u64)ata_read_sectors((u32)a1, (u8 *)a2, (u32)a3);
    case XHG_SYS_DWRITES:
        return (u64)ata_write_sectors((u32)a1, (const u8 *)a2, (u32)a3);
    case XHG_SYS_NETINFO:
        /* V0.49: e1000 probe results (MAC + MMIO BAR) */
        return (u64)net_info((u64 *)a1);
    case XHG_SYS_NETSEND:
        /* V0.50: push one frame out the e1000 TX ring */
        return (u64)net_send((const u8 *)a1, (u32)a2);
    case XHG_SYS_NETRECV:
        /* V0.51: poll one frame off the e1000 RX ring */
        return (u64)net_recv((u8 *)a1, (u32)a2);
    case XHG_SYS_FBINFO:
        /* a1 = user pointer to 4 u64s: w/h/pitch/phys-addr */
        if (a1 == 0)
            return (u64)XHG_EINVAL;
        console_fb_info((u64 *)a1);
        return XHG_OK;
    case XHG_SYS_GETKEY:
        /* V0.16: non-blocking key read for ring-3 (-1 when empty).
         * The IRQ1 ring already buffers keystrokes while the shell
         * is not polling, so a foreground task simply drains it. */
        return (u64)(i64)keyboard_poll();
    case XHG_SYS_GETMOUSE:
        /* V0.17: drain accumulated mouse deltas + button state.
         * Packed u64: bits 0-7 buttons (L/R/M), 8-23 dx16, 24-39 dy16
         * (two's complement, screen coords: +x right, +y down). */
        return mouse_read();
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
    u64 a3 = frame[11];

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
    if (nr == XHG_SYS_SIGRET) {
        /* SIGRET never returns: the interrupted frame comes back
         * out of the task struct. */
        task_sigret();
    }
    if (nr == XHG_SYS_PIPE_RB) {
        /* Non-blocking fast path first; an empty pipe parks the
         * caller on its kernel stack (RAX = ERESTART) — also
         * noreturn. -1 means "cannot block": report it to the user. */
        u64 n = pipe_read((u8 *)a1, a2);
        if (n > 0) {
            frame[14] = n;
            return;
        }
        frame[14] = (u64)task_block_current(frame, 0);
        return;
    }
    if (nr == XHG_SYS_PIPE_GB) {
        /* V0.11: blocking read from a named pipe. Same shape as
         * PIPE_RB, but parked per-pipe: only a write to this pipe
         * (or its deletion) wakes the caller. An invalid id returns
         * -1 instead of parking forever. V0.44: with every write end
         * closed, an empty pipe returns 0 (EOF) instead of parking. */
        i64 n = pipe_read_from((i64)a1, (u8 *)a2, a3);
        if (n != 0) {                    /* data or error */
            frame[14] = (u64)n;
            return;
        }
        if (!pipe_write_open((i64)a1)) { /* EOF: all writers gone */
            frame[14] = 0;
            return;
        }
        frame[14] = (u64)task_block_current(frame, (int)a1);
        return;
    }
    if (nr == XHG_SYS_PIPE_WB) {
        /* V0.23: blocking pipe write, mirror of PIPE_GB. A write that
         * makes progress (or errors) returns immediately; a write to
         * a full pipe parks the caller on that pipe — a read (or the
         * pipe's deletion) wakes it, ring 3 resumes with ERESTART and
         * the user wrapper retries. Parking only happens when nothing
         * was written yet, so the retry never double-writes. */
        i64 n = pipe_put((i64)a1, (const u8 *)a2, a3);
        if (n != 0) {                    /* progress or error */
            frame[14] = (u64)n;
            return;
        }
        frame[14] = (u64)task_block_current(frame, (int)a1);
        return;
    }
    frame[14] = syscall_dispatch(nr, a1, a2, a3);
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
    return syscall_dispatch(nr, a1, a2, 0);
}
