/* XHG Turbo X V0.9 — fork + wait demo (lingguang rewrite).
 * Parent forks a child that exits with code 123; the parent polls WAIT
 * (non-blocking) until the zombie is reaped, then prints the packed
 * child id + exit code. Exit 42 on success, 8 on timeout.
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

#define SYS_EXIT  1
#define SYS_WRITE 2
#define SYS_FORK  7
#define SYS_WAIT  10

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
    u64 start = (u64)sys3(5, 0, 0);
    while ((u64)sys3(5, 0, 0) < start + n) {
        /* busy-wait: the scheduler keeps the other task moving */
    }
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    i64 child = sys3(SYS_FORK, 0, 0);

    if (child == 0) {
        put_str("[child] alive, exiting with code 123\n");
        sys3(SYS_EXIT, 123, 0);
        return;
    }
    if (child < 0) {
        put_str("[parent] fork failed\n");
        sys3(SYS_EXIT, 1, 0);
        return;
    }

    put_str("[parent] forked child, polling wait...\n");
    for (int i = 0; i < 200; i++) {
        i64 r = sys3(SYS_WAIT, (u64)-1, 0);
        if (r >= 0) {
            u64 pid  = (u64)r >> 32;
            u64 code = (u32)r;
            put_str("[parent] reaped child ");
            put_num(pid);
            put_str(", exit code ");
            put_num(code);
            put_str("\n");
            sys3(SYS_EXIT, 42, 0);
            return;
        }
        wait_ticks(2);
    }
    put_str("[parent] wait timed out\n");
    sys3(SYS_EXIT, 8, 0);
}
