/* XHG Turbo X V0.7 — two-task demo program (lingguang rewrite).
 * One binary, two instances: _start receives the task id in RDI (the
 * scheduler's synthetic frame plants it there). Each task loops 6
 * times: busy-waits ~8 ticks via the TICKS syscall, reports its
 * identity via the new PID syscall, then EXITs with its id. With the
 * 15-tick quantum the two tasks interleave on screen.
 */
typedef unsigned long u64;

static u64 syscall3(u64 nr, u64 a1, u64 a2)
{
    u64 ret;
    /* "memory": the kernel reads our buffers through this syscall, so
     * the compiler must not sink pending stores past it. */
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2)
                 : "memory");
    return ret;
}

#define SYS_EXIT  1
#define SYS_WRITE 2
#define SYS_TICKS 5
#define SYS_PID   6

static void wait_ticks(u64 span)
{
    u64 start = syscall3(SYS_TICKS, 0, 0);
    while (syscall3(SYS_TICKS, 0, 0) < start + span) {
        /* busy-wait: the scheduler keeps both tasks moving */
    }
}

void _start(u64 id)
{
    char line[64];
    u64  pid = syscall3(SYS_PID, 0, 0);   /* cross-check with RDI */
    char tag = (pid == 0) ? 'A' : 'B';

    for (int i = 1; i <= 6; i++) {
        wait_ticks(8);

        /* "[A] alive, ticks=NNN (iter i/6)\n" */
        u64 t = syscall3(SYS_TICKS, 0, 0);
        int p = 0;
        line[p++] = '['; line[p++] = tag; line[p++] = ']';
        line[p++] = ' ';
        const char *m = "alive, ticks=";
        for (int k = 0; m[k]; k++) line[p++] = m[k];
        if (t == 0) {
            line[p++] = '0';
        } else {
            char digits[20]; int d = 0;
            u64 v = t;
            while (v) { digits[d++] = (char)('0' + (v % 10)); v /= 10; }
            while (d) line[p++] = digits[--d];
        }
        const char *tail = " (pid=";
        for (int k = 0; tail[k]; k++) line[p++] = tail[k];
        line[p++] = (char)('0' + pid);
        line[p++] = ')';
        line[p++] = '\n';
        syscall3(SYS_WRITE, (u64)line, (u64)p);
    }

    syscall3(SYS_EXIT, id, 0);
    for (;;)
        asm volatile("hlt");
}
