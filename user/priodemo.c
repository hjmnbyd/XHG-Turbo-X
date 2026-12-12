/* XHG Turbo X V0.11 — task priority demo (lingguang rewrite).
 * The parent forks A and B. B sets NICE(3) immediately; A busy-waits
 * 100 ticks first (so both forks are done and B is already at prio 3),
 * then sets NICE(1). With priority-aware preemption B (highest)
 * monopolizes the CPU until it exits 90, then A (middle) runs to
 * exit 60, and only then does the prio-0 parent get to reap them.
 * The parent reaps by pid: WAIT(B) must return 90 and WAIT(A) 60.
 * Exit 42 when the order is right, 8 if not.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long i64;

static i64 sys3(u64 nr, u64 a1, u64 a2)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2)
                 : "memory");
    return ret;
}

#define SYS_EXIT   1
#define SYS_WRITE  2
#define SYS_FORK   7
#define SYS_WAIT   10
#define SYS_TICKS  5
#define SYS_NICE   26

static void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys3(SYS_WRITE, (u64)s, n);
}

static void put_num(u64 v)
{
    char buf[21];
    int i = 20;
    buf[i] = 0;
    if (v == 0) {
        put_str("0");
        return;
    }
    while (v) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    put_str(&buf[i]);
}

static void wait_ticks(u64 n)
{
    u64 start = (u64)sys3(SYS_TICKS, 0, 0);
    while ((u64)sys3(SYS_TICKS, 0, 0) < start + n) {
        /* busy-wait */
    }
}

static void busy_count(u64 n)
{
    volatile u64 s = 0;
    for (u64 i = 0; i < n; i++)
        s += i;
    (void)s;
}

/* reap a specific pid; polls until it is a zombie */
static i64 reap(i64 pid)
{
    for (int i = 0; i < 500; i++) {
        i64 r = sys3(SYS_WAIT, (u64)pid, 0);
        if (r >= 0)
            return r;
        wait_ticks(2);
    }
    return -1;
}

void _start(u64 argc, u64 argv) __attribute__((section(".text.start")));
void _start(u64 argc, u64 argv)
{
    (void)argc;
    (void)argv;

    i64 a = sys3(SYS_FORK, 0, 0);
    if (a == 0) {
        /* A: wait until B exists and sits at prio 3, then raise */
        wait_ticks(100);
        sys3(SYS_NICE, 1, 0);               /* middle priority */
        put_str("[A] prio 1, counting...\n");
        busy_count(3000000);
        put_str("[A] done\n");
        sys3(SYS_EXIT, 60, 0);
        return;
    }
    if (a < 0) {
        put_str("[prio] fork A failed\n");
        sys3(SYS_EXIT, 1, 0);
        return;
    }

    i64 b = sys3(SYS_FORK, 0, 0);
    if (b == 0) {
        sys3(SYS_NICE, 3, 0);               /* highest priority */
        put_str("[B] prio 3, counting...\n");
        busy_count(3000000);
        put_str("[B] done\n");
        sys3(SYS_EXIT, 90, 0);
        return;
    }
    if (b < 0) {
        put_str("[prio] fork B failed\n");
        sys3(SYS_EXIT, 2, 0);
        return;
    }

    put_str("[parent] prio 0, waiting for both children\n");
    i64 rb = reap(b);
    i64 ra = reap(a);
    if (rb < 0 || ra < 0) {
        put_str("[prio] wait timed out\n");
        sys3(SYS_EXIT, 9, 0);
        return;
    }
    put_str("[parent] reaped B, exit code ");
    put_num((u64)(u32)rb);
    put_str("\n");
    put_str("[parent] reaped A, exit code ");
    put_num((u64)(u32)ra);
    put_str("\n");

    /* B (90) must finish before A (60) */
    if ((u32)rb == 90 && (u32)ra == 60) {
        put_str("[prio] order correct: B outran A\n");
        sys3(SYS_EXIT, 42, 0);
        return;
    }
    put_str("[prio] wrong order!\n");
    sys3(SYS_EXIT, 8, 0);
}
