/* XHG Turbo X V0.38 — truncate demo (lingguang rewrite).
 * Exercises XDFS truncate: shrink frees the sectors past the new EOF
 * (scattered entries, the indirect block and the direct-run tail all
 * turn free at once when the file fits in the run again), growth
 * fills the new region with zeros. The inode write-back is the
 * commit point.
 *   boot1 (build): shrink a 30000B file to 10000B, then 120B, then 0;
 *     rebuild it at 70000B (64 direct + 73 scattered) and shrink to
 *     65000B (scattered tail trimmed); grow a 5000B file to 9000B and
 *     check the new region reads back as zeros; error paths (missing,
 *     directory, past the size cap).
 *   boot2 (verify): both files survive the reboot byte-for-byte; one
 *     more shrink lands mid-run and verifies.
 * Exits 0 with "[trunc] ok: ..." on success.
 */
#include "xdfs.h"

#define SYS_BRK 12

#define T_LEN1  30000u     /* first build size */
#define T_LEN2  10000u     /* shrink 1: stays in the direct run */
#define T_LEN3  120u       /* shrink 2: single partial sector */
#define T_BIG   70000u     /* rebuild: 64 direct + 73 scattered */
#define T_TRIM  65000u     /* shrink 3: scattered tail trimmed */
#define G_LEN1  5000u      /* grow demo: initial size */
#define G_LEN2  9000u      /* grow demo: after truncate */

static void nf(int code)
{
    put_str("[trunc] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static u8 *bufs(void)
{
    i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
    if (base <= 0)
        nf(1);
    i64 nb = xdfs_sys4(SYS_BRK, (u64)base + 81920, 0, 0);
    if (nb < base + 81920)
        nf(2);
    return (u8 *)base;
}

/* deterministic pattern, pure function of the pattern id */
static void fill(u8 *buf, u32 id, u32 len)
{
    for (u32 k = 0; k < len; k++)
        buf[k] = (u8)(k * 7 + id * 29 + 11);
}

static void must_size(const char *path, u32 want)
{
    u32 sz;
    if (xdfs_stat2(path, &sz, 0, 0, 0) != XDFS_OK || sz != want)
        nf(3);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    u8 *exp = bufs();          /* expected content, pattern id 1 */
    u8 *gexp = exp + T_BIG;    /* grow file, pattern id 2 */
    u8 *zero = gexp + G_LEN2;  /* zero block for grow checks */

    u32 sz;
    if (xdfs_stat2("t.txt", &sz, 0, 0, 0) == XDFS_OK) {
        /* ---------- boot 2: everything survived ---------- */
        if (sz != T_TRIM)
            nf(11);
        fill(exp, 1, T_TRIM);
        if (xdfs_verify("t.txt", exp, T_TRIM) != XDFS_OK)
            nf(11);
        put_str("[trunc] boot2: t.txt 65000B persist, verified\n");

        if (xdfs_stat2("g.txt", &sz, 0, 0, 0) != XDFS_OK || sz != G_LEN2)
            nf(12);
        fill(gexp, 2, G_LEN1);
        for (u32 k = G_LEN1; k < G_LEN2; k++)
            gexp[k] = 0;
        if (xdfs_verify("g.txt", gexp, G_LEN2) != XDFS_OK)
            nf(12);
        put_str("[trunc] boot2: g.txt grown region still zero, verified\n");

        /* one more shrink lands mid-run and verifies */
        if (xdfs_truncate("g.txt", 300) != XDFS_OK)
            nf(13);
        must_size("g.txt", 300);
        fill(gexp, 2, 300);
        if (xdfs_verify("g.txt", gexp, 300) != XDFS_OK)
            nf(13);
        put_str("[trunc] boot2: g.txt shrunk to 300B, verified\n");
        put_str("[trunc] ok: reboot truncate verified\n");
        xdfs_sys4(SYS_EXIT, 0, 0, 0);
    }

    /* ---------- boot 1: build, shrink, grow ---------- */
    fill(exp, 1, T_LEN1);
    if (xdfs_create("t.txt", exp, T_LEN1) != XDFS_OK)
        nf(4);

    /* shrink 1: 30000B -> 10000B, both inside the direct run */
    if (xdfs_truncate("t.txt", T_LEN2) != XDFS_OK)
        nf(5);
    must_size("t.txt", T_LEN2);
    if (xdfs_verify("t.txt", exp, T_LEN2) != XDFS_OK)
        nf(5);
    put_str("[trunc] shrink 1: 30000B -> 10000B, verified\n");

    /* shrink 2: down to a single partial sector */
    if (xdfs_truncate("t.txt", T_LEN3) != XDFS_OK)
        nf(5);
    must_size("t.txt", T_LEN3);
    if (xdfs_verify("t.txt", exp, T_LEN3) != XDFS_OK)
        nf(5);
    put_str("[trunc] shrink 2: 10000B -> 120B, verified\n");

    /* shrink 3: to zero */
    if (xdfs_truncate("t.txt", 0) != XDFS_OK)
        nf(5);
    must_size("t.txt", 0);
    put_str("[trunc] shrink 3: 120B -> 0B, verified\n");

    /* rebuild big: 70000B = 64 direct + 73 scattered, then trim the
     * scattered tail down to 63 entries (65000B = 127 sectors) */
    if (xdfs_delete("t.txt") != XDFS_OK)
        nf(6);
    fill(exp, 1, T_BIG);
    if (xdfs_create("t.txt", exp, T_BIG) != XDFS_OK)
        nf(6);
    if (xdfs_truncate("t.txt", T_TRIM) != XDFS_OK)
        nf(6);
    must_size("t.txt", T_TRIM);
    if (xdfs_verify("t.txt", exp, T_TRIM) != XDFS_OK)
        nf(6);
    put_str("[trunc] shrink 4: 70000B scattered -> 65000B, verified\n");

    /* grow: 5000B -> 9000B, the new region must read back as zeros */
    fill(gexp, 2, G_LEN1);
    if (xdfs_create("g.txt", gexp, G_LEN1) != XDFS_OK)
        nf(7);
    if (xdfs_truncate("g.txt", G_LEN2) != XDFS_OK)
        nf(7);
    must_size("g.txt", G_LEN2);
    if (xdfs_read("g.txt", gexp, G_LEN2) != G_LEN2)
        nf(7);
    fill(exp, 2, G_LEN1);
    for (u32 k = 0; k < G_LEN1; k++)
        if (gexp[k] != exp[k])
            nf(7);
    for (u32 k = G_LEN1; k < G_LEN2; k++)
        if (gexp[k] != 0)
            nf(7);
    (void)zero;
    put_str("[trunc] grow: 5000B -> 9000B, new region zero-filled, verified\n");

    /* error paths */
    if (xdfs_truncate("nope.txt", 100) != XDFS_E_MISSING)
        nf(8);
    put_str("[trunc] truncate missing rejected: -6\n");
    if (xdfs_mkdir("tdir") != XDFS_OK)
        nf(8);
    if (xdfs_truncate("tdir", 100) != XDFS_E_MISSING)
        nf(8);
    put_str("[trunc] truncate directory rejected: -6\n");
    if (xdfs_truncate("g.txt", 170000) != XDFS_E_TOOBIG)
        nf(8);
    put_str("[trunc] truncate past cap rejected: -2\n");
    if (xdfs_delete("tdir") != XDFS_OK)
        nf(8);
    put_str("[trunc] helper dir torn down, slot freed\n");

    if (xdfs_list() != XDFS_OK)
        nf(9);

    put_str("[trunc] ok: v4 truncate verified\n");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
