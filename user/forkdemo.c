/* XHG Turbo X V0.8 — fork + pipe demo (lingguang rewrite).
 * The initial task (slot 0) forks a real child: same code, same RIP,
 * own cloned stack. Parent writes a message into the global pipe, the
 * child polls it, prints what it got, and both exit. Fork returns the
 * child id in the parent and 0 in the child.
 */
typedef unsigned long u64;
typedef long i64;

static u64 sys3(u64 nr, u64 a1, u64 a2)
{
    u64 ret;
    /* "memory": the kernel reads our buffers through this syscall */
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2)
                 : "memory");
    return ret;
}

#define SYS_EXIT   1
#define SYS_WRITE  2
#define SYS_TICKS  5
#define SYS_FORK   7
#define SYS_PIPE_W 8
#define SYS_PIPE_R 9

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

static void wait_ticks(u64 span)
{
    u64 start = sys3(SYS_TICKS, 0, 0);
    while (sys3(SYS_TICKS, 0, 0) < start + span) {
        /* busy-wait: the scheduler keeps the other task moving */
    }
}

static const char parent_msg[] = "greetings from parent via pipe";

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    i64 child = (i64)sys3(SYS_FORK, 0, 0);

    if (child < 0) {
        put_str("[parent] fork failed\n");
        sys3(SYS_EXIT, 1, 0);
        return;
    }

    if (child == 0) {
        /* child: fork returned 0, same code, own cloned stack */
        char buf[64];
        put_str("[child]  born via fork, waiting on pipe...\n");
        for (int i = 0; i < 200; i++) {
            i64 n = (i64)sys3(SYS_PIPE_R, (u64)buf, sizeof(buf));
            if (n > 0) {
                put_str("[child]  pipe read: ");
                sys3(SYS_WRITE, (u64)buf, (u64)n);
                put_str("\n");
                sys3(SYS_EXIT, 7, 0);
                return;
            }
            wait_ticks(2);
        }
        put_str("[child]  pipe stayed empty, giving up\n");
        sys3(SYS_EXIT, 8, 0);
        return;
    }

    /* parent: fork returned the child id */
    put_str("[parent] forked child id=");
    put_num((u64)child);
    put_str("\n");
    wait_ticks(5);
    sys3(SYS_PIPE_W, (u64)parent_msg, sizeof(parent_msg) - 1);
    put_str("[parent] pipe written\n");
    wait_ticks(5);
    put_str("[parent] exiting\n");
    sys3(SYS_EXIT, 42, 0);
}
