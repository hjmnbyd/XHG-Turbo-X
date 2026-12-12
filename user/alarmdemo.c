/* XHG Turbo X V0.11 — alarm demo (lingguang rewrite).
 * Registers a handler for signal 2, then arms ALARM(50, 2) — 50 ticks
 * (~0.5 s) from now. The main flow busy-waits; at the target tick the
 * kernel turns the alarm into a pending signal, the handler fires in
 * the middle of the wait, prints and SIGRETs. Exit 42 on success.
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
#define SYS_ALARM  25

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
        /* busy-wait: the alarm fires somewhere in here */
    }
}

/* The handler: entered by the kernel with RDI = signal number.
 * It must end with SIGRET, which never returns. */
static void my_handler(u64 sig)
{
    put_str("[handler] alarm fired, signal ");
    put_num(sig);
    put_str("\n");
    sys4(SYS_SIGRET, 0, 0, 0);
}

void _start(u64 argc, u64 argv) __attribute__((section(".text.start")));
void _start(u64 argc, u64 argv)
{
    (void)argc;
    (void)argv;

    if (sys4(SYS_SIGNAL, 0, 2, (u64)my_handler) != 0) {
        put_str("[alarmdemo] sigaction failed\n");
        sys4(SYS_EXIT, 1, 0, 0);
        return;
    }

    put_str("[alarmdemo] arming alarm: 50 ticks, signal 2\n");
    if (sys4(SYS_ALARM, 50, 2, 0) != 0) {
        put_str("[alarmdemo] alarm failed\n");
        sys4(SYS_EXIT, 2, 0, 0);
        return;
    }

    put_str("[alarmdemo] busy-waiting 200 ticks...\n");
    wait_ticks(200);                  /* handler fires in here */

    put_str("[alarmdemo] done\n");
    sys4(SYS_EXIT, 42, 0, 0);
}
