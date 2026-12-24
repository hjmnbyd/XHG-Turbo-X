/* XHG Turbo X V0.36 — append demo (lingguang rewrite).
 * Exercises XDFS append: grow an existing file without rewriting it.
 * Bytes that fit the tail of the last partial sector are patched in
 * place; whole new sectors extend the direct run while it stays under
 * the 64-sector cap and the run is free, otherwise they join the
 * scattered list (the indirect block is allocated on first use). The
 * inode size update is the commit point, so a failed append leaves
 * the file untouched.
 *   boot1 (build): create log.txt (700 B, partial tail), then append
 *     four chunks that walk every allocation path — tail patch plus
 *     direct extension, a pure direct-run extension, the 64-sector
 *     cap crossing into scattered space — verifying the whole file
 *     byte-for-byte after each. Also append inside a subdirectory,
 *     and check the error paths (missing file, zero length, oversize).
 *   boot2 (verify): the 39200-byte file survives the reboot through
 *     its on-disk scattered LBAs; appending again grows the scattered
 *     list and verifies.
 * Exits 0 with "[app] ok: ..." on success.
 */
#include "xdfs.h"

#define SYS_BRK 12

#define C0_LEN  700u      /* initial: 2 sectors, tail 188 bytes */
#define C1_LEN  500u      /* tail patch 324 + 1 new sector -> 1200 */
#define C2_LEN  30000u    /* pure direct extension -> 31200 (61 sec) */
#define C3_LEN  8000u     /* cap crossing -> 39200 (64 direct + 13 scat) */
#define C4_LEN  1000u     /* boot2: scattered growth -> 40200 */
#define S_LEN   400u      /* subdir file initial */
#define SA_LEN  200u      /* subdir append -> 600 */

static void nf(int code)
{
    put_str("[app] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static u8 *bufs(void)
{
    i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
    if (base <= 0)
        nf(1);
    i64 nb = xdfs_sys4(SYS_BRK, (u64)base + 70000, 0, 0);
    if (nb < base + 70000)
        nf(2);
    return (u8 *)base;
}

/* deterministic chunk content, pure function of the chunk id */
static void fill(u8 *buf, u32 id, u32 len)
{
    for (u32 k = 0; k < len; k++)
        buf[k] = (u8)(k * 31 + id * 57 + 9);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    u8 *exp = bufs();          /* expected whole-file content */
    u8 *chk = exp + 42000;     /* next chunk being appended */

    int fresh = xdfs_probe();
    if (fresh < 0)
        nf(3);
    if (fresh) {
        if (xdfs_format() != XDFS_OK)
            nf(4);
        put_str("[app] formatted v4\n");
    }

    u32 size = 0;
    if (xdfs_stat2("log.txt", &size, 0, 0, 0) == XDFS_OK) {
        /* ---------- boot 2: everything survived ---------- */
        for (u32 i = 0; i < size; i++) {  /* rebuild expected content */
            u32 off = i;
            u32 cid;
            if (off < C0_LEN) { cid = 0; }
            else if (off < C0_LEN + C1_LEN) { cid = 1; off -= C0_LEN; }
            else if (off < C0_LEN + C1_LEN + C2_LEN) { cid = 2; off -= C0_LEN + C1_LEN; }
            else if (off < C0_LEN + C1_LEN + C2_LEN + C3_LEN) { cid = 3; off -= C0_LEN + C1_LEN + C2_LEN; }
            else { cid = 4; off -= C0_LEN + C1_LEN + C2_LEN + C3_LEN; }
            exp[i] = (u8)(off * 31 + cid * 57 + 9);
        }
        if (xdfs_verify("log.txt", exp, size) != XDFS_OK)
            nf(11);
        put_str("[app] boot2: 39200B persist across reboot, verified\n");

        fill(chk, 4, C4_LEN);
        if (xdfs_append("log.txt", chk, C4_LEN) != XDFS_OK)
            nf(12);
        for (u32 k = 0; k < C4_LEN; k++)
            exp[size + k] = chk[k];
        size += C4_LEN;
        if (xdfs_verify("log.txt", exp, size) != XDFS_OK)
            nf(12);
        put_str("[app] append after reboot: scattered +2, size 40200, verified\n");
        put_str("[app] ok: reboot append verified\n");
        xdfs_sys4(SYS_EXIT, 0, 0, 0);
    }

    /* ---------- boot 1: build and append ---------- */
    fill(chk, 0, C0_LEN);
    if (xdfs_create("log.txt", chk, C0_LEN) != XDFS_OK)
        nf(5);
    for (u32 k = 0; k < C0_LEN; k++)
        exp[k] = chk[k];
    size = C0_LEN;
    put_str("[app] log.txt created 700B\n");

    /* append 1: tail patch (324B) + 1 new direct sector */
    fill(chk, 1, C1_LEN);
    if (xdfs_append("log.txt", chk, C1_LEN) != XDFS_OK)
        nf(6);
    for (u32 k = 0; k < C1_LEN; k++)
        exp[size + k] = chk[k];
    size += C1_LEN;
    if (xdfs_verify("log.txt", exp, size) != XDFS_OK)
        nf(6);
    put_str("[app] append 1: tail patch + direct sector, size 1200, verified\n");

    /* append 2: pure direct-run extension (3 -> 61 sectors) */
    fill(chk, 2, C2_LEN);
    if (xdfs_append("log.txt", chk, C2_LEN) != XDFS_OK)
        nf(7);
    for (u32 k = 0; k < C2_LEN; k++)
        exp[size + k] = chk[k];
    size += C2_LEN;
    if (xdfs_verify("log.txt", exp, size) != XDFS_OK)
        nf(7);
    put_str("[app] append 2: direct run extension, size 31200, verified\n");

    /* append 3: cross the 64-sector cap — direct run finishes at 64,
     * the rest goes scattered (indirect block allocated here) */
    fill(chk, 3, C3_LEN);
    if (xdfs_append("log.txt", chk, C3_LEN) != XDFS_OK)
        nf(8);
    for (u32 k = 0; k < C3_LEN; k++)
        exp[size + k] = chk[k];
    size += C3_LEN;
    if (xdfs_verify("log.txt", exp, size) != XDFS_OK)
        nf(8);
    put_str("[app] append 3: direct cap + scattered tail, size 39200, verified\n");

    /* append inside a subdirectory */
    if (xdfs_mkdir("logs") != XDFS_OK)
        nf(9);
    fill(chk, 5, S_LEN);
    if (xdfs_create("logs/app.log", chk, S_LEN) != XDFS_OK)
        nf(9);
    fill(chk, 6, SA_LEN);
    if (xdfs_append("logs/app.log", chk, SA_LEN) != XDFS_OK)
        nf(9);
    u8 sbuf[600];
    for (u32 k = 0; k < S_LEN; k++)
        sbuf[k] = (u8)(k * 31 + 5 * 57 + 9);
    for (u32 k = 0; k < SA_LEN; k++)
        sbuf[S_LEN + k] = (u8)(k * 31 + 6 * 57 + 9);
    if (xdfs_verify("logs/app.log", sbuf, S_LEN + SA_LEN) != XDFS_OK)
        nf(9);
    put_str("[app] subdir append: logs/app.log 600B, verified\n");

    /* error paths */
    if (xdfs_append("nope.txt", chk, 10) != XDFS_E_MISSING)
        nf(10);
    put_str("[app] append missing rejected: -6\n");
    if (xdfs_append("log.txt", chk, 0) != XDFS_OK)
        nf(10);
    u32 sz0;
    if (xdfs_stat2("log.txt", &sz0, 0, 0, 0) != XDFS_OK || sz0 != size)
        nf(10);
    put_str("[app] zero-length append: size unchanged\n");
    if (xdfs_append("log.txt", chk, 200000) != XDFS_E_TOOBIG)
        nf(10);
    put_str("[app] oversize append rejected: -2\n");

    if (xdfs_list() != XDFS_OK)
        nf(13);

    put_str("[app] ok: v4 append verified\n");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
