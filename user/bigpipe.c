/* XHG Turbo X V0.43 — big-pipe demo (lingguang rewrite).
 * Exercises XHG_SYS_PIPE_BIG (36): a pipe whose ring buffer is
 * kmalloc'd in the kernel with a caller-chosen capacity (here 4 KB,
 * usable 4095 bytes), instead of the fixed 256-byte static buffers.
 *   1. capacity probe: fill the pipe to exactly usable bytes, one
 *      more PUT writes 0 (full), drain and verify byte-for-byte.
 *   2. throughput: fork a writer that pushes 20000 bytes through the
 *      4 KB pipe with PIPE_WB (blocking) while the parent reads with
 *      PIPE_GB (blocking) and verifies every byte — many full/empty
 *      park/wake cycles in one run.
 *   3. small pipes (PIPE_NEW, static buffer) still work afterwards.
 *   4. V0.43: 16-slot pipe table — 7 small + 8 big allocate, full
 *      table refuses more, free-then-reuse works.
 * Exits 0 with "[bigpipe] ok: ..." on success.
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

#define SYS_EXIT     1
#define SYS_WRITE    2
#define SYS_TICKS    5
#define SYS_FORK     7
#define SYS_WAIT     10
#define SYS_PIPE_NEW 19
#define SYS_PIPE_PUT 20
#define SYS_PIPE_GET 21
#define SYS_PIPE_GB  22
#define SYS_PIPE_DEL 23
#define SYS_PIPE_WB  30
#define SYS_PIPE_BIG 36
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

static void bf(int code)
{
    put_str("[bigpipe] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    sys3(SYS_EXIT, (u64)code, 0);
}

/* deterministic byte pattern */
static u8 pat(u32 i)
{
    return (u8)((i * 2654435761u + 12345u) >> 24);
}

/* blocking write with user-side restart: partial writes are normal
 * (the kernel writes whatever fits), so keep pushing the remainder */
static void pipe_wb(i64 id, const u8 *buf, u64 len)
{
    u64 off = 0;
    while (off < len) {
        i64 n = sys4(SYS_PIPE_WB, (u64)id, (u64)(buf + off), len - off);
        if (n == ERESTART)
            continue;                /* parked on a full pipe, retry */
        if (n < 0)
            bf(9);
        off += (u64)n;
    }
}

/* blocking read with user-side restart */
static i64 pipe_gb(i64 id, u8 *buf, u64 len)
{
    i64 n;
    do {
        n = sys4(SYS_PIPE_GB, (u64)id, (u64)buf, len);
    } while (n == ERESTART);
    return n;
}

static u8 chunk[1024];
static u8 rbuf[1024];

void _start(u64 argc, u64 argv) __attribute__((section(".text.start")));
void _start(u64 argc, u64 argv)
{
    (void)argc;
    (void)argv;

    /* ---- 1. big pipe + capacity probe ---- */
    i64 id = sys3(SYS_PIPE_BIG, 4096, 0);
    if (id < 8)
        bf(1);                       /* want a big slot (8..15, V0.43) */

    /* fill to the brim: usable must be exactly 4095; the pattern is
     * continuous across PUTs (position = global offset) */
    u64 total = 0;
    for (int k = 0; k < 5; k++) {
        u32 len = (total + 1000 <= 4095) ? 1000 : (u32)(4095 - total);
        for (u32 i = 0; i < len; i++)
            chunk[i] = pat((u32)total + i);
        i64 n = sys4(SYS_PIPE_PUT, id, (u64)chunk, len);
        if (n != (i64)len)
            bf(2);
        total += (u64)n;
        if (total >= 4095)
            break;
    }
    if (total != 4095)
        bf(4);                       /* usable capacity mismatch */
    if (sys4(SYS_PIPE_PUT, id, (u64)chunk, 1) != 0)
        bf(5);                       /* full pipe must write nothing */
    put_str("[bigpipe] capacity probe: 4095 bytes in, full pipe takes 0\n");

    /* drain and verify */
    u64 got = 0;
    u32 expect = 0;
    for (;;) {
        i64 m = sys4(SYS_PIPE_GET, id, (u64)rbuf, 1000);
        if (m < 0)
            bf(6);
        if (m == 0)
            break;
        for (i64 k = 0; k < m; k++) {
            if (rbuf[k] != pat(expect++))
                bf(7);
        }
        got += (u64)m;
    }
    if (got != 4095)
        bf(8);
    put_str("[bigpipe] drained 4095 bytes, all match\n");

    /* ---- 2. 20000 bytes through the 4 KB pipe, forked pair ---- */
    i64 child = sys3(SYS_FORK, 0, 0);
    if (child == 0) {
        u32 w = 0;
        while (w < 20000) {
            u32 len = 20000 - w;
            if (len > 777)
                len = 777;
            for (u32 i = 0; i < len; i++)
                chunk[i] = pat(w + i);
            pipe_wb(id, chunk, len);
            w += len;
        }
        sys3(SYS_EXIT, 7, 0);
        return;
    }
    if (child < 0)
        bf(10);

    u64 rx = 0;
    u32 e = 0;
    while (rx < 20000) {
        i64 m = pipe_gb(id, rbuf, 1000);
        if (m <= 0)
            bf(11);
        for (i64 k = 0; k < m; k++) {
            if (rbuf[k] != pat(e++))
                bf(12);
        }
        rx += (u64)m;
    }
    put_str("[bigpipe] 20000 bytes through the 4KB pipe, all match\n");

    /* reap the child: WAIT is non-blocking and returns
     * (slot << 32) | exit_code, so poll until it appears */
    u64 t0 = (u64)sys3(SYS_TICKS, 0, 0);
    i64 st;
    for (;;) {
        st = sys3(SYS_WAIT, child, 0);
        if (st >= 0)
            break;
        if ((u64)sys3(SYS_TICKS, 0, 0) > t0 + 200)
            bf(13);                  /* child never became a zombie */
    }
    if ((st & 0xffffffffull) != 7)
        bf(13);
    put_str("[bigpipe] child reaped, exit 7\n");

    if (sys3(SYS_PIPE_DEL, id, 0) != 0)
        bf(14);
    put_str("[bigpipe] big pipe deleted, heap block released\n");

    /* ---- 3. small pipes still work ---- */
    i64 sp = sys3(SYS_PIPE_NEW, 0, 0);
    if (sp < 1 || sp > 7)
        bf(15);
    if (sys4(SYS_PIPE_PUT, sp, (u64)"ok", 2) != 2)
        bf(16);
    if (sys4(SYS_PIPE_GET, sp, (u64)rbuf, 8) != 2 ||
        rbuf[0] != 'o' || rbuf[1] != 'k')
        bf(17);
    sys3(SYS_PIPE_DEL, sp, 0);

    /* ---- 4. V0.43: 16-slot table, fill to the brim ----
     * 7 small slots (1..7) + 8 big slots (8..15). The phase-1 big
     * pipe (id 8) is already closed, so all 15 allocatable ids must
     * come up: 7 small + 8 big, then everything frees and one more
     * of each kind still allocates. */
    i64 small[7], big[8];
    int ns = 0, nb = 0;
    for (int k = 0; k < 7; k++) {
        small[ns] = sys3(SYS_PIPE_NEW, 0, 0);
        if (small[ns] < 1 || small[ns] > 7)
            bf(18);                  /* small table should hold 7 */
        ns++;
    }
    for (int k = 0; k < 8; k++) {
        big[nb] = sys3(SYS_PIPE_BIG, 2048, 0);
        if (big[nb] < 8 || big[nb] > 15)
            bf(19);                  /* big table should hold 8 */
        nb++;
    }
    if (sys3(SYS_PIPE_NEW, 0, 0) != -1)
        bf(20);                      /* small table must be full */
    if (sys3(SYS_PIPE_BIG, 2048, 0) != -1)
        bf(21);                      /* big table must be full */
    put_str("[bigpipe] 16-slot table: 7 small + 8 big allocated, full\n");
    for (int k = 0; k < ns; k++)
        sys3(SYS_PIPE_DEL, small[k], 0);
    for (int k = 0; k < nb; k++)
        sys3(SYS_PIPE_DEL, big[k], 0);
    i64 rs = sys3(SYS_PIPE_NEW, 0, 0);
    i64 rb = sys3(SYS_PIPE_BIG, 2048, 0);
    if (rs < 1 || rb < 8)
        bf(22);                      /* reuse after free must work */
    sys3(SYS_PIPE_DEL, rs, 0);
    sys3(SYS_PIPE_DEL, rb, 0);
    put_str("[bigpipe] all 15 pipes freed, reuse verified\n");

    put_str("[bigpipe] ok: 20000 bytes through 4KB pipe + 16-slot table, all verified\n");
    sys3(SYS_EXIT, 0, 0);
}
