/* XHG Turbo X V0.25 — scheduler statistics demo (lingguang rewrite).
 * Two forked children busy-loop at the same priority, so the
 * scheduler must preempt and re-pick them every 15-tick quantum.
 * Each child reads the new SCHEDSTAT syscall (31): times picked by
 * the scheduler, and timer ticks spent running. Both counters must
 * grow between the two reads. Exit 7 on success, 9 if they did not.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long i64;

static i64 sys4(u64 nr, u64 a1, u64 a2, u64 a3)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                 : "memory");
    return ret;
}

#define SYS_EXIT   1
#define SYS_WRITE  2
#define SYS_TICKS  5
#define SYS_FORK   7
#define SYS_WAIT   10
#define SYS_SCHEDSTAT 31

static void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys4(SYS_WRITE, (u64)s, n, 0);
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
    u64 start = (u64)sys4(SYS_TICKS, 0, 0, 0);
    while ((u64)sys4(SYS_TICKS, 0, 0, 0) < start + n) {
        /* busy-wait: we keep the CPU and get preempted in here */
    }
}

static u64 g_switches;
static u64 g_ticks;

static void read_stats(void)
{
    g_ticks = 0;
    g_switches = (u64)sys4(SYS_SCHEDSTAT, (u64)&g_ticks, 0, 0);
}

static void reporter(void)
{
    wait_ticks(20);                 /* warm up: get onto the CPU */
    read_stats();
    u64 c1 = g_switches, t1 = g_ticks;
    put_str("[schedstat] pass1: switches=");
    put_num(c1);
    put_str(" ticks=");
    put_num(t1);
    put_str("\n");

    wait_ticks(40);                 /* several quanta of preemption */
    read_stats();
    u64 c2 = g_switches, t2 = g_ticks;
    put_str("[schedstat] pass2: switches=");
    put_num(c2);
    put_str(" ticks=");
    put_num(t2);
    put_str("\n");

    if (c2 > c1 && t2 > t1) {
        put_str("[schedstat] ok: both counters grew across quanta\n");
        sys4(SYS_EXIT, 7, 0, 0);
    }
    put_str("[schedstat] counters did not grow\n");
    sys4(SYS_EXIT, 9, 0, 0);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    for (int k = 0; k < 2; k++) {
        i64 child = (i64)sys4(SYS_FORK, 0, 0, 0);
        if (child < 0) {
            put_str("[schedstat] fork failed\n");
            sys4(SYS_EXIT, 1, 0, 0);
            return;
        }
        if (child == 0)
            reporter();             /* noreturn */
    }

    /* parent: poll-reap both reporters (WAIT is non-blocking) */
    int reaped = 0;
    while (reaped < 2) {
        i64 r = sys4(SYS_WAIT, (u64)-1, 0, 0);
        if (r >= 0) {
            u64 code = (u32)r;
            if (code != 7) {
                put_str("[schedstat] a reporter failed\n");
                sys4(SYS_EXIT, 8, 0, 0);
                return;
            }
            reaped++;
        } else {
            wait_ticks(5);          /* reporters still running */
        }
    }
    put_str("[schedstat] both reporters done, stats verified\n");
    sys4(SYS_EXIT, 42, 0, 0);
}
