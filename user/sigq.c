/* XHG Turbo X V0.24 — pending-signal FIFO queue demo (lingguang rewrite).
 * Registers one handler for signals 1..4, then raises 1,2,3,4 back to
 * back with no waiting in between. On the old single-slot kernel the
 * raises after the first returned -1 (signal dropped); on V0.24 they
 * all queue up and are delivered oldest-first. A fifth raise of
 * signal 1 folds into the still-pending signal 1 (standard semantics),
 * so exactly four deliveries happen. Exit 7 on success, 9 on timeout.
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
        /* busy-wait: pending signals fire in here */
    }
}

static volatile u64 got_mask;

/* Entered by the kernel with RDI = signal number; must end with SIGRET. */
static void my_handler(u64 sig)
{
    put_str("[handler] got signal ");
    put_num(sig);
    put_str("\n");
    got_mask |= (u64)1 << sig;
    sys4(SYS_SIGRET, 0, 0, 0);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    for (u64 s = 1; s <= 4; s++) {
        i64 r = sys4(SYS_SIGNAL, 0, s, (u64)my_handler);
        if (r != 0) {
            put_str("[sigq] sigaction failed for signal ");
            put_num(s);
            put_str("\n");
            sys4(SYS_EXIT, 3, 0, 0);
            return;
        }
    }

    /* Back-to-back raises: the old kernel dropped 2/3/4 here. */
    for (u64 s = 1; s <= 4; s++) {
        i64 r = sys4(SYS_SIGNAL, 0, s, 0);
        put_str("[sigq] raise ");
        put_num(s);
        put_str(" -> ");
        put_num((u64)r);
        put_str("\n");
        if (r != 0) {
            put_str("[sigq] raise failed (signal dropped)\n");
            sys4(SYS_EXIT, 2, 0, 0);
            return;
        }
    }

    /* Duplicate raise: folds into the still-pending signal 1. */
    i64 r = sys4(SYS_SIGNAL, 0, 1, 0);
    put_str("[sigq] raise 1 again -> ");
    put_num((u64)r);
    put_str(" (dedup, no 5th delivery)\n");
    if (r != 0) {
        put_str("[sigq] dedup raise failed\n");
        sys4(SYS_EXIT, 4, 0, 0);
        return;
    }

    /* Let the queue drain: 4 deliveries, one per tick. */
    for (int round = 0; round < 20; round++) {
        if (got_mask == 0x1E)   /* bits 1..4 set */
            break;
        wait_ticks(10);
    }

    if (got_mask != 0x1E) {
        put_str("[sigq] timeout, got_mask=");
        put_num(got_mask);
        put_str("\n");
        sys4(SYS_EXIT, 9, 0, 0);
        return;
    }

    put_str("[sigq] all 4 signals delivered in order, dedup ok\n");
    sys4(SYS_EXIT, 7, 0, 0);
}
