/* XHG Turbo X V0.10 — signal handler demo (lingguang rewrite).
 * Registers a handler for signal 1, then raises it on itself three
 * times. Each raise returns immediately; the handler fires at the
 * next ring-3 timer tick, prints, and SIGRETs back into the middle
 * of the busy-wait. Exit 42 on success.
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
#define SYS_SIGNAL 13
#define SYS_SIGRET 14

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
        /* busy-wait: the handler fires somewhere in here */
    }
}

/* The handler: entered by the kernel with RDI = signal number.
 * It must end with SIGRET, which never returns. */
static void my_handler(u64 sig)
{
    put_str("[handler] got signal ");
    put_num(sig);
    put_str("\n");
    sys4(SYS_SIGRET, 0, 0, 0);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    i64 r = sys4(SYS_SIGNAL, 0, 1, (u64)my_handler);  /* register */
    if (r != 0) {
        put_str("[sigdemo] sigaction failed\n");
        sys4(SYS_EXIT, 1, 0, 0);
        return;
    }

    for (int round = 1; round <= 3; round++) {
        put_str("[sigdemo] round ");
        put_num((u64)round);
        put_str(": raising signal 1\n");
        r = sys4(SYS_SIGNAL, 0, 1, 0);    /* raise on self */
        if (r != 0) {
            put_str("[sigdemo] raise failed\n");
            sys4(SYS_EXIT, 2, 0, 0);
            return;
        }
        wait_ticks(30);                   /* handler fires in here */
    }

    put_str("[sigdemo] done\n");
    sys4(SYS_EXIT, 42, 0, 0);
}
