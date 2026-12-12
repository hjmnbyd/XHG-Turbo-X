/* XHG Turbo X V0.11 — two-pipe ping/pong demo (lingguang rewrite).
 * The parent allocates two pipes (PIPE_NEW): pipe a carries "ping"
 * parent->child, pipe b carries "pong" child->parent. Both sides use
 * PIPE_GB (blocking read, parked per-pipe), so the rounds interleave
 * naturally: whoever has no data sleeps until the other writes.
 * After 3 rounds the child exits 7, the parent reaps it, deletes both
 * pipes and exits 42.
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

static i64 sys4(u64 nr, u64 a1, u64 a2, u64 a3)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                 : "memory");
    return ret;
}

#define SYS_EXIT     1
#define SYS_WRITE    2
#define SYS_FORK     7
#define SYS_WAIT     10
#define SYS_TICKS    5
#define SYS_PIPE_NEW 19
#define SYS_PIPE_PUT 20
#define SYS_PIPE_GB  22
#define SYS_PIPE_DEL 23
#define ERESTART     (-16)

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
        /* busy-wait: the scheduler keeps the other task moving */
    }
}

/* blocking read with user-side restart: -16 means "parked, retry" */
static i64 pipe_gb(i64 id, char *buf, u64 len)
{
    i64 n;
    do {
        n = sys4(SYS_PIPE_GB, (u64)id, (u64)buf, len);
    } while (n == ERESTART);
    return n;
}

void _start(u64 argc, u64 argv) __attribute__((section(".text.start")));
void _start(u64 argc, u64 argv)
{
    (void)argc;
    (void)argv;

    i64 pa = sys3(SYS_PIPE_NEW, 0, 0);   /* parent -> child */
    i64 pb = sys3(SYS_PIPE_NEW, 0, 0);   /* child -> parent */
    if (pa < 0 || pb < 0) {
        put_str("[ping] pipe_new failed\n");
        sys3(SYS_EXIT, 1, 0);
        return;
    }

    i64 child = sys3(SYS_FORK, 0, 0);
    if (child == 0) {
        char buf[64];
        for (int round = 1; round <= 3; round++) {
            i64 n = pipe_gb(pa, buf, 64);        /* waits for "ping" */
            if (n < 0) {
                put_str("[pong] pipe read failed\n");
                sys3(SYS_EXIT, 3, 0);
                return;
            }
            put_str("[pong] round ");
            put_num((u64)round);
            put_str(" got: ");
            sys3(SYS_WRITE, (u64)buf, (u64)n);
            put_str("\n");
            sys4(SYS_PIPE_PUT, pb, (u64)"pong", 4);
        }
        sys3(SYS_EXIT, 7, 0);
        return;
    }
    if (child < 0) {
        put_str("[ping] fork failed\n");
        sys3(SYS_EXIT, 2, 0);
        return;
    }

    for (int round = 1; round <= 3; round++) {
        wait_ticks(20);                          /* let the child block */
        char tag[16] = "ping-1";
        tag[5] = (char)('0' + round);
        sys4(SYS_PIPE_PUT, pa, (u64)tag, 6);
        char buf[64];
        i64 n = pipe_gb(pb, buf, 64);            /* waits for "pong" */
        if (n < 0) {
            put_str("[ping] pipe read failed\n");
            sys3(SYS_EXIT, 4, 0);
            return;
        }
        put_str("[ping] round ");
        put_num((u64)round);
        put_str(" got: ");
        sys3(SYS_WRITE, (u64)buf, (u64)n);
        put_str("\n");
    }

    for (int i = 0; i < 200; i++) {
        i64 r = sys3(SYS_WAIT, (u64)-1, 0);
        if (r >= 0) {
            u64 pid  = (u64)r >> 32;
            u64 code = (u32)r;
            put_str("[ping] reaped child ");
            put_num(pid);
            put_str(", exit code ");
            put_num(code);
            put_str(code == 7 ? " (as expected)\n" : "\n");
            sys3(SYS_PIPE_DEL, pa, 0);
            sys3(SYS_PIPE_DEL, pb, 0);
            sys3(SYS_EXIT, 42, 0);
            return;
        }
        wait_ticks(2);
    }
    put_str("[ping] wait timed out\n");
    sys3(SYS_EXIT, 8, 0);
}
