/* XHG Turbo X V0.44 — pipe EOF demo (lingguang rewrite).
 * Exercises the write-end refcount (PIPE_WOPEN 37 / PIPE_WCLOSE 38)
 * and the new EOF rule: once every write end is closed, a blocking
 * read (PIPE_GB) on the drained pipe returns 0 instead of parking
 * forever. Creation counts as one write end, so old programs that
 * never touch the new calls behave exactly as before.
 *   1. refcount math: WOPEN twice -> 3, WCLOSE -> 2, WCLOSE -> 1,
 *      WCLOSE -> 0; WCLOSE past zero refuses (-1).
 *   2. drain-then-EOF: the child reads three chunks, then blocks on
 *      the empty pipe; the parent closes the last write end, the
 *      child wakes and reads 0 (EOF), never -1.
 *   3. EOF wakes a parked reader: the child parks on a fresh empty
 *      pipe before any data ever flows; the parent sleeps, then
 *      closes the write end — the child's retry sees EOF (0).
 *   4. data-before-EOF ordering: bytes written before the last
 *      WCLOSE are all delivered first; EOF only after the drain.
 * Exits 0 with "[eofpipe] ok: ..." on success.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;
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

static i64 sys4(u64 nr, u64 a1, u64 a2, u64 a3)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                 : "memory");
    return ret;
}

#define SYS_EXIT      1
#define SYS_WRITE     2
#define SYS_TICKS     5
#define SYS_FORK      7
#define SYS_WAIT      10
#define SYS_PIPE_NEW  19
#define SYS_PIPE_PUT  20
#define SYS_PIPE_GET  21
#define SYS_PIPE_GB   22
#define SYS_PIPE_DEL  23
#define SYS_PIPE_WOPEN  37
#define SYS_PIPE_WCLOSE 38
#define ERESTART (-16)

/* blocking read: the kernel answers ERESTART whenever it parks or
 * wakes this task; retry until real data or EOF(0) comes back */
static i64 pipe_gb(i64 p, void *buf, u64 len)
{
    i64 n;
    do {
        n = sys4(SYS_PIPE_GB, (u64)p, (u64)buf, len);
    } while (n == ERESTART);
    return n;
}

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

static void ef(int code)
{
    put_str("[eofpipe] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    sys3(SYS_EXIT, (u64)(i64)code, 0);
}

/* busy-wait ~n ticks so the other task makes progress first */
static void nap(u64 ticks)
{
    u64 start = (u64)sys3(SYS_TICKS, 0, 0);
    while ((u64)sys3(SYS_TICKS, 0, 0) - start < ticks)
        /* spin */;
}

/* reap a child: WAIT is non-blocking and returns (slot << 32) | code */
static void reap(i64 pid, int err)
{
    u64 t0 = (u64)sys3(SYS_TICKS, 0, 0);
    for (;;) {
        i64 st = sys3(SYS_WAIT, (u64)pid, 0);
        if (st >= 0) {
            if ((st & 0xffffffffull) != 0) ef(err);
            return;
        }
        if ((u64)sys3(SYS_TICKS, 0, 0) > t0 + 200)
            ef(err);                  /* child never became a zombie */
    }
}

static i64 xstrcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return (i64)((u8)*a - (u8)*b);
}

int main(void);
void _start(u64 argc, u64 argv) __attribute__((section(".text.start")));
void _start(u64 argc, u64 argv)
{
    (void)argc;
    (void)argv;
    main();
}

int main(void)
{
    /* ---- 1. refcount math (no fork needed) ---- */
    {
        i64 p = sys3(SYS_PIPE_NEW, 0, 0);
        if (p < 0) ef(1);
        if (sys3(SYS_PIPE_WOPEN, (u64)p, 0) != 2) ef(2);
        if (sys3(SYS_PIPE_WOPEN, (u64)p, 0) != 3) ef(3);
        if (sys3(SYS_PIPE_WCLOSE, (u64)p, 0) != 2) ef(4);
        if (sys3(SYS_PIPE_WCLOSE, (u64)p, 0) != 1) ef(5);
        if (sys3(SYS_PIPE_WCLOSE, (u64)p, 0) != 0) ef(6);
        if (sys3(SYS_PIPE_WCLOSE, (u64)p, 0) != -1) ef(7);  /* past zero */
        /* endpoint calls on a bogus id refuse */
        if (sys3(SYS_PIPE_WOPEN, 999, 0) != -1) ef(8);
        if (sys3(SYS_PIPE_WCLOSE, 999, 0) != -1) ef(9);
        if (sys3(SYS_PIPE_DEL, (u64)p, 0) != 0) ef(10);
        put_str("[eofpipe] refcount ok: 1+2 opens, 3 closes, past-zero -1\n");
    }

    /* ---- 2 + 4. drain-then-EOF with data ordering ---- */
    {
        i64 p = sys3(SYS_PIPE_NEW, 0, 0);
        if (p < 0) ef(11);
        i64 pid = (i64)sys3(SYS_FORK, 0, 0);
        if (pid == 0) {
            /* child: read three chunks, then expect exactly one EOF */
            char buf[16];
            for (int c = 0; c < 3; c++) {
                /* ask for exactly one 4-byte chunk: a pipe read may
                 * return everything buffered up to the request size,
                 * so a late wake must not swallow two chunks at once */
                i64 n = pipe_gb(p, buf, 4);
                if (n != 4) ef(20 + c);
                if (xstrcmp(buf, c == 0 ? "AAA" : c == 1 ? "BBB" : "CCC") != 0)
                    ef(30 + c);
            }
            i64 n = pipe_gb(p, buf, 16);
            if (n != 0) ef(40);          /* 0 = EOF, not -1 */
            put_str("[eofpipe] child: 3 chunks + EOF(0), order kept\n");
            sys3(SYS_EXIT, 0, 0);
        }
        if (pid < 0) ef(12);
        /* parent: write with gaps so the child must park between
         * chunks, then drop the last write end */
        nap(6);
        if (sys4(SYS_PIPE_PUT, (u64)p, (u64)"AAA", 4) != 4) ef(13);
        nap(6);
        if (sys4(SYS_PIPE_PUT, (u64)p, (u64)"BBB", 4) != 4) ef(14);
        nap(6);
        if (sys4(SYS_PIPE_PUT, (u64)p, (u64)"CCC", 4) != 4) ef(15);
        nap(15);                          /* let the child drain fully */
        if (sys3(SYS_PIPE_WCLOSE, (u64)p, 0) != 0) ef(16);
        reap(pid, 17);
        if (sys3(SYS_PIPE_DEL, (u64)p, 0) != 0) ef(18);
        put_str("[eofpipe] drain-then-EOF ok: child exited 0\n");
    }

    /* ---- 3. EOF wakes a reader parked before any data ---- */
    {
        i64 p = sys3(SYS_PIPE_NEW, 0, 0);
        if (p < 0) ef(21);
        i64 pid = (i64)sys3(SYS_FORK, 0, 0);
        if (pid == 0) {
            char buf[8];
            nap(4);                       /* park first: parent naps 30 */
            i64 n = pipe_gb(p, buf, 8);
            if (n != 0) ef(50);           /* woken by WCLOSE, sees EOF */
            put_str("[eofpipe] parked reader woken by close, read 0\n");
            sys3(SYS_EXIT, 0, 0);
        }
        if (pid < 0) ef(22);
        nap(30);                          /* child is parked by now */
        if (sys3(SYS_PIPE_WCLOSE, (u64)p, 0) != 0) ef(23);
        reap(pid, 24);
        if (sys3(SYS_PIPE_DEL, (u64)p, 0) != 0) ef(25);
        put_str("[eofpipe] close-wakes-parked-reader ok\n");
    }

    put_str("[eofpipe] ok: refcount, drain-then-EOF, parked-reader wake, all verified\n");
    sys3(SYS_EXIT, 0, 0);
    return 0;
}
