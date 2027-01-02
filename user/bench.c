/* XHG Turbo X V0.47 — write/read-combining benchmark demo (lingguang rewrite).
 * Exercises the V0.46 XDFS write-performance paths and the V0.47
 * chunked-read paths: chunked
 * multi-sector writes (one FLUSH per XDFS_WCHUNK sectors instead of
 * one per sector), the merged tail (patched tail sector + first
 * extension sectors in one command) and the scattered fallback.
 *   boot1 (build): create a 65536B file (64 direct + 64 scattered)
 *     straight from one buffer, then build a 33400B file with 100
 *     appends of 333B (every append patches a tail sector and extends
 *     the run — the merged-tail path); both phases timed with the
 *     kernel tick counter; byte-for-byte verify.
 *   boot2 (verify): both files survive the reboot; one more merged
 *     -tail append of 700B lands mid-run and verifies.
 * Exits 0 with "[bench] ok: ..." on success.
 */
#include "xdfs.h"

#define SYS_BRK  12
#define SYS_TICKS 5
#define SYS_EXIT  1

#define B_LEN   65536u    /* create bench.bin: 128 sectors */
#define A_FIRST 100u      /* bench2.bin initial size */
#define A_N     100u      /* number of appends */
#define A_STEP  333u      /* append size: always a tail patch */
#define A_TOTAL (A_FIRST + A_N * A_STEP)   /* 33400B = 64 direct + 2 scat */
#define A_GROW  700u      /* boot2 merged-tail append */

static void nf(int code)
{
    put_str("[bench] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static u8 *big_buf;
static u8 *pat;

static u8 *bufs(void)
{
    i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
    if (base <= 0)
        nf(1);
    /* move the break far enough for both working buffers */
    i64 nb = xdfs_sys4(SYS_BRK,
                       base + (i64)(B_LEN + A_TOTAL + A_GROW + 2048), 0, 0);
    if (nb < base + (i64)(B_LEN + A_TOTAL + A_GROW + 2048))
        nf(2);
    big_buf = (u8 *)base;
    pat = big_buf + B_LEN + 512;
    return big_buf;
}

static void fill(u8 *p, u32 n)
{
    for (u32 i = 0; i < n; i++)
        p[i] = (u8)(i * 7 + (i >> 9) * 13);
}

static u64 ticks(void)
{
    return (u64)xdfs_sys4(SYS_TICKS, 0, 0, 0);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    bufs();

    u32 sz;
    if (xdfs_stat2("bench.bin", &sz, 0, 0, 0) != XDFS_OK) {
        /* phase 1: one-shot create of 128 sectors (64 direct + 64
         * scattered), timed */
        fill(big_buf, B_LEN);
        u64 t0 = ticks();
        if (xdfs_create("bench.bin", big_buf, B_LEN) != XDFS_OK)
            nf(10);
        u64 t1 = ticks();
        put_str("[bench] create 65536B in ");
        put_num(t1 - t0);
        put_str(" ticks (chunked multi-sector)\n");
        t0 = ticks();
        if (xdfs_verify("bench.bin", big_buf, B_LEN) != XDFS_OK)
            nf(11);
        t1 = ticks();
        put_str("[bench] verify 65536B in ");
        put_num(t1 - t0);
        put_str(" ticks (chunked reads)\n");

        /* phase 2: 100 appends of 333B — every one patches a tail
         * sector and extends the run (merged tail), timed */
        fill(pat, A_TOTAL);
        if (xdfs_create("bench2.bin", pat, A_FIRST) != XDFS_OK)
            nf(12);
        t0 = ticks();
        for (u32 k = 0; k < A_N; k++) {
            u32 off = A_FIRST + k * A_STEP;
            if (xdfs_append("bench2.bin", pat + off, A_STEP) != XDFS_OK)
                nf(13);
        }
        t1 = ticks();
        put_str("[bench] append 100x333B to 33400B in ");
        put_num(t1 - t0);
        put_str(" ticks (merged tail + chunks)\n");
        t0 = ticks();
        if (xdfs_verify("bench2.bin", pat, A_TOTAL) != XDFS_OK)
            nf(14);
        t1 = ticks();
        put_str("[bench] verify 33400B in ");
        put_num(t1 - t0);
        put_str(" ticks (chunked reads)\n");
        put_str("[bench] build: both files verified byte-for-byte\n");
        put_str("[bench] ok: write-combining verified\n");
        xdfs_sys4(SYS_EXIT, 0, 0, 0);
    }

    /* boot2: persistence + one more merged-tail append */
    fill(big_buf, B_LEN);
    if (xdfs_verify("bench.bin", big_buf, B_LEN) != XDFS_OK)
        nf(20);
    fill(pat, A_TOTAL + A_GROW);
    if (xdfs_verify("bench2.bin", pat, A_TOTAL) != XDFS_OK)
        nf(21);
    if (xdfs_append("bench2.bin", pat + A_TOTAL, A_GROW) != XDFS_OK)
        nf(22);
    if (xdfs_verify("bench2.bin", pat, A_TOTAL + A_GROW) != XDFS_OK)
        nf(23);
    put_str("[bench] boot2: both files persist, verified\n");
    put_str("[bench] boot2: append +700B into scattered tail, size 34100, verified\n");
    put_str("[bench] ok: reboot persistence verified\n");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
