/* XHG Turbo X V0.23 — blocking pipe write demo (lingguang rewrite).
 * Mirror of pipeb: the parent writes 300 bytes through PIPE_WB into
 * the 255-byte global pipe (CAP-1 usable). The first write fills it
 * (partial write, 255 returned); the second hits a full pipe, parks
 * (kernel ERESTART, the wrapper retries) until the child's reads
 * free space, then completes with the remaining 45. The child
 * verifies the byte stream (a double write from a bad restart would
 * corrupt it), exits 7; the parent reaps it and exits 42.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef long i64;
typedef unsigned char u8;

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

#define SYS_EXIT    1
#define SYS_WRITE   2
#define SYS_FORK    7
#define SYS_WAIT    10
#define SYS_TICKS   5
#define SYS_PIPE_WB 30
#define SYS_PIPE_RB 15
#define ERESTART    (-16)

#define TOTAL 300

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

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    i64 child = sys3(SYS_FORK, 0, 0);

    if (child == 0) {
        u8 buf[64];
        u64 total = 0, bad = 0;
        put_str("[child] blocking on the pipe...\n");
        while (total < TOTAL) {
            i64 n;
            do {
                n = sys3(SYS_PIPE_RB, (u64)buf, 64);  /* parks when empty */
            } while (n == ERESTART);
            if (n < 0) {
                put_str("[child] pipe read failed\n");
                sys3(SYS_EXIT, 3, 0);
                return;
            }
            for (i64 k = 0; k < n; k++)
                if (buf[k] != (u8)('0' + ((total + (u64)k) % 10)))
                    bad++;
            total += (u64)n;
            put_str("[child] read ");
            put_num((u64)n);
            put_str(", total ");
            put_num(total);
            put_str("/300\n");
        }
        if (bad != 0) {
            put_str("[child] DATA CORRUPT: ");
            put_num(bad);
            put_str(" bad bytes\n");
            sys3(SYS_EXIT, 9, 0);
            return;
        }
        put_str("[child] stream verified, 300/300 bytes intact\n");
        sys3(SYS_EXIT, 7, 0);
        return;
    }
    if (child < 0) {
        put_str("[parent] fork failed\n");
        sys3(SYS_EXIT, 1, 0);
        return;
    }

    u8 msg[TOTAL];
    for (int i = 0; i < TOTAL; i++)
        msg[i] = (u8)('0' + ((u64)i % 10));

    put_str("[parent] forked child, letting it block first\n");
    wait_ticks(50);

    u64 written = 0;
    while (written < TOTAL) {
        i64 n;
        do {                                 /* ERESTART = parked, retry */
            n = sys4(SYS_PIPE_WB, 0, (u64)msg + written, TOTAL - written);
        } while (n == ERESTART);
        if (n < 0) {
            put_str("[parent] pipe write failed\n");
            sys3(SYS_EXIT, 4, 0);
            return;
        }
        written += (u64)n;
        put_str("[parent] write returned ");
        put_num((u64)n);
        put_str(", written ");
        put_num(written);
        put_str("/300\n");
        if (written < TOTAL)
            put_str("[parent] pipe full - next write will park\n");
    }
    put_str("[parent] all 300 bytes written, waiting for the child\n");

    for (int i = 0; i < 400; i++) {
        i64 r = sys3(SYS_WAIT, (u64)-1, 0);
        if (r >= 0) {
            u64 pid  = (u64)r >> 32;
            u64 code = (u32)r;
            put_str("[parent] reaped child ");
            put_num(pid);
            put_str(", exit code ");
            put_num(code);
            put_str(code == 7 ? " (as expected)\n" : "\n");
            sys3(SYS_EXIT, 42, 0);
            return;
        }
        wait_ticks(2);
    }
    put_str("[parent] wait timed out\n");
    sys3(SYS_EXIT, 8, 0);
}
