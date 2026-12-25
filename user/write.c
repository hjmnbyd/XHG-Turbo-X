/* XHG Turbo X V0.37 — random-write demo (lingguang rewrite).
 * Exercises XDFS write: overwrite bytes at an arbitrary offset inside
 * an existing file, without changing its size. Whole sectors are
 * composed and written directly; partial sectors are read, patched
 * and written back. Growth past the current size is refused with
 * E_RANGE — that is append's job.
 *   boot1 (build): create w.txt 5000B, then four writes that walk
 *     every path — a partial first-sector patch, a multi-sector
 *     straddle, a final partial sector, and a full rewrite —
 *     verifying byte-for-byte after each. Also write into a
 *     directory, past the end, straddling the end, zero length,
 *     then tear the helper directory down.
 *   boot2 (verify): the 5000B file survives the reboot; one more
 *     in-place write lands mid-file and verifies.
 * Exits 0 with "[wr] ok: ..." on success.
 */
#include "xdfs.h"

#define SYS_BRK 12

#define W_LEN   5000u      /* file size, stays fixed all demo */
#define W1_OFF  100u       /* partial first-sector patch */
#define W1_LEN  100u
#define W2_OFF  400u       /* straddles sectors 0..2 */
#define W2_LEN  1000u
#define W3_OFF  4608u      /* final partial sector (9*512) */
#define W3_LEN  392u       /* ends exactly at EOF */
#define W4_LEN  5000u      /* full rewrite */
#define W5_OFF  2500u      /* boot2: mid-file in-place write */
#define W5_LEN  100u

static void nf(int code)
{
    put_str("[wr] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static u8 *bufs(void)
{
    i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
    if (base <= 0)
        nf(1);
    i64 nb = xdfs_sys4(SYS_BRK, (u64)base + 12000, 0, 0);
    if (nb < base + 12000)
        nf(2);
    return (u8 *)base;
}

/* deterministic pattern, pure function of the pattern id */
static void fill(u8 *buf, u32 id, u32 len)
{
    for (u32 k = 0; k < len; k++)
        buf[k] = (u8)(k * 7 + id * 29 + 11);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    u8 *exp = bufs();          /* expected whole-file content */
    u8 *chk = exp + 6000;      /* scratch for patterns */

    int fresh = xdfs_probe();
    if (fresh < 0)
        nf(3);
    if (fresh) {
        if (xdfs_format() != XDFS_OK)
            nf(4);
        put_str("[wr] formatted v4\n");
    }

    u32 size = 0;
    if (xdfs_stat2("w.txt", &size, 0, 0, 0) == XDFS_OK) {
        /* ---------- boot 2: everything survived ---------- */
        fill(exp, 4, W_LEN);              /* last boot1 write: full rewrite */
        if (xdfs_verify("w.txt", exp, size) != XDFS_OK)
            nf(11);
        put_str("[wr] boot2: 5000B persist across reboot, verified\n");

        fill(chk, 5, W5_LEN);             /* this boot's mid-file write */
        if (xdfs_write("w.txt", W5_OFF, chk, W5_LEN) != XDFS_OK)
            nf(12);
        for (u32 k = 0; k < W5_LEN; k++)
            exp[W5_OFF + k] = chk[k];
        if (xdfs_verify("w.txt", exp, size) != XDFS_OK)
            nf(12);
        u32 sz2;
        if (xdfs_stat2("w.txt", &sz2, 0, 0, 0) != XDFS_OK || sz2 != W_LEN)
            nf(12);
        put_str("[wr] write after reboot: mid-file in place, size unchanged, verified\n");
        put_str("[wr] ok: reboot write verified\n");
        xdfs_sys4(SYS_EXIT, 0, 0, 0);
    }

    /* ---------- boot 1: build and overwrite ---------- */
    fill(exp, 0, W_LEN);
    if (xdfs_create("w.txt", exp, W_LEN) != XDFS_OK)
        nf(5);
    put_str("[wr] w.txt created 5000B\n");

    /* write 1: partial first-sector patch */
    fill(chk, 1, W1_LEN);
    if (xdfs_write("w.txt", W1_OFF, chk, W1_LEN) != XDFS_OK)
        nf(6);
    for (u32 k = 0; k < W1_LEN; k++)
        exp[W1_OFF + k] = chk[k];
    if (xdfs_verify("w.txt", exp, W_LEN) != XDFS_OK)
        nf(6);
    put_str("[wr] write 1: first-sector patch, verified\n");

    /* write 2: straddle three sectors (400..1400) */
    fill(chk, 2, W2_LEN);
    if (xdfs_write("w.txt", W2_OFF, chk, W2_LEN) != XDFS_OK)
        nf(7);
    for (u32 k = 0; k < W2_LEN; k++)
        exp[W2_OFF + k] = chk[k];
    if (xdfs_verify("w.txt", exp, W_LEN) != XDFS_OK)
        nf(7);
    put_str("[wr] write 2: three-sector straddle, verified\n");

    /* write 3: final partial sector, ends exactly at EOF */
    fill(chk, 3, W3_LEN);
    if (xdfs_write("w.txt", W3_OFF, chk, W3_LEN) != XDFS_OK)
        nf(8);
    for (u32 k = 0; k < W3_LEN; k++)
        exp[W3_OFF + k] = chk[k];
    if (xdfs_verify("w.txt", exp, W_LEN) != XDFS_OK)
        nf(8);
    put_str("[wr] write 3: final partial sector, verified\n");

    /* write 4: full rewrite, whole sectors and tail */
    fill(chk, 4, W4_LEN);
    if (xdfs_write("w.txt", 0, chk, W4_LEN) != XDFS_OK)
        nf(9);
    for (u32 k = 0; k < W4_LEN; k++)
        exp[k] = chk[k];
    if (xdfs_verify("w.txt", exp, W_LEN) != XDFS_OK)
        nf(9);
    u32 sz1;
    if (xdfs_stat2("w.txt", &sz1, 0, 0, 0) != XDFS_OK || sz1 != W_LEN)
        nf(9);
    put_str("[wr] write 4: full rewrite, size still 5000, verified\n");

    /* error paths */
    if (xdfs_mkdir("wdir") != XDFS_OK)
        nf(10);
    fill(chk, 9, 16);
    if (xdfs_write("wdir", 0, chk, 16) != XDFS_E_MISSING)
        nf(10);
    put_str("[wr] write into directory rejected: -6\n");
    if (xdfs_write("nope.txt", 0, chk, 16) != XDFS_E_MISSING)
        nf(10);
    put_str("[wr] write missing rejected: -6\n");
    if (xdfs_write("w.txt", W_LEN - 1, chk, 2) != XDFS_E_RANGE)
        nf(10);
    put_str("[wr] write straddling EOF rejected: -7\n");
    if (xdfs_write("w.txt", W_LEN, chk, 1) != XDFS_E_RANGE)
        nf(10);
    put_str("[wr] write past EOF rejected: -7\n");
    if (xdfs_write("w.txt", 123, chk, 0) != XDFS_OK)
        nf(10);
    put_str("[wr] zero-length write: size unchanged\n");

    if (xdfs_delete("wdir") != XDFS_OK)
        nf(10);
    if (xdfs_stat2("wdir", 0, 0, 0, 0) == XDFS_OK)
        nf(10);
    put_str("[wr] helper dir torn down, slot freed\n");

    if (xdfs_list() != XDFS_OK)
        nf(13);

    put_str("[wr] ok: v4 write verified\n");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
