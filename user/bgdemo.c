/* XHG Turbo X V0.9 — background task demo (lingguang rewrite).
 * Prints a round line every 20 ticks for 8 rounds (~1.6 s), then exits
 * with code 7. Launched by `runbg`: the timer tick alternates between
 * this task and the shell poll loop, so the user can type commands
 * while it runs.
 */
typedef unsigned long u64;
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
        /* busy-wait: the shell poll loop keeps the CPU shared */
    }
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    for (int i = 1; i <= 8; i++) {
        put_str("[bg] alive, round ");
        put_num((u64)i);
        put_str("\n");
        wait_ticks(20);
    }
    put_str("[bg] done\n");
    sys3(SYS_EXIT, 7, 0);
}
