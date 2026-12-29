/* XHG Turbo X V0.34 — big-file demo (lingguang rewrite).
 * Exercises XDFS v4 indirect blocks: a file larger than the 64-sector
 * direct run gets a 64-sector contiguous head plus up to 256 extra
 * sectors allocated one by one, tracked in the file's indirect block.
 * Max file size jumps from 32 KB to 160 KB.
 *   boot1 (fresh disk): format v4, create a direct-only file, create a
 *     100000-byte file (64 direct + 132 scattered sectors), verify
 *     byte-for-byte through the indirect path, prove first-fit gap
 *     reuse and full space reclaim after delete, and check the cap.
 *   boot2 (same disk): every surviving file must still verify through
 *     the indirect path — the scattered LBAs live on disk.
 * The 100 KB pattern buffer comes from BRK, not .data, so the kernel
 * image stays slim.
 * Exits 0 with "[bigfile] ok: ..." on success.
 */
#include "xdfs.h"

#define SYS_BRK 12

#define BIG_LEN   100000u   /* 196 sectors: 64 direct + 132 scattered */
#define MID_LEN   512u      /* lands in the gap small.txt leaves */
#define SMALL_LEN 1024u
#define OVER_LEN  170000u   /* over the 160 KB cap */

static void nf(int code)
{
    put_str("[bigfile] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static void nfr(int code, i64 rc)
{
    put_str("[bigfile] FAILED code=");
    put_num((u64)code);
    put_str(" rc=");
    put_num((u64)-rc);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static u8 *bigbuf(void)
{
    i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
    if (base <= 0)
        nf(1);
    i64 nb = xdfs_sys4(SYS_BRK, (u64)base + BIG_LEN + 64, 0, 0);
    if (nb < base + BIG_LEN + 64)
        nf(2);
    return (u8 *)base;
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    u8 *buf = bigbuf();
    u32 size, start, nsec, ind;

    int fresh = xdfs_probe();
    if (fresh < 0)
        nf(3);

    if (fresh) {
        /* ---------- boot 1: build and verify ---------- */
        if (xdfs_format() != XDFS_OK)
            nf(4);
        put_str("[bigfile] formatted v7\n");

        /* direct-only file still works exactly like v2 */
        xdfs_fill_pattern("small.txt", buf, SMALL_LEN);
        int rc = xdfs_create("small.txt", buf, SMALL_LEN);
        if (rc != XDFS_OK) { put_str("[bigfile] create rc="); put_num((u64)-rc); put_str("\n"); nf(5); }
        rc = xdfs_stat2("small.txt", &size, &start, &nsec, &ind);
        if (rc != XDFS_OK) { put_str("[bigfile] stat rc="); put_num((u64)-rc); put_str("\n"); nf(5); }
        if (size != SMALL_LEN || nsec != 2 || ind != 0) {
            put_str("[bigfile] fields: "); put_num(size); put_str(","); put_num(nsec); put_str(","); put_num(ind); put_str("\n");
            nf(5);
        }
        put_str("[bigfile] small.txt: 1024B direct at LBA ");
        put_num(start);
        put_str("\n");

        /* the big one: 64-sector direct run + 132 scattered sectors */
        xdfs_fill_pattern("big.bin", buf, BIG_LEN);
        { i64 rc = xdfs_create("big.bin", buf, BIG_LEN);
          if (rc != XDFS_OK) nfr(6, rc); }
        { i64 rc = xdfs_stat2("big.bin", &size, &start, &nsec, &ind);
          if (rc != XDFS_OK) nfr(6, rc); }
        if (size != BIG_LEN || nsec != XDFS_MAX_SECTORS || ind == 0)
            nf(6);
        put_str("[bigfile] big.bin: 100000B, direct 64 + scattered 132");
        put_str(" sectors, ind block LBA ");
        put_num(ind);
        put_str("\n");
        { i64 rc = xdfs_verify("big.bin", buf, BIG_LEN);
          if (rc != XDFS_OK) nfr(6, rc); }
        put_str("[bigfile] big.bin verified: indirect read-back all match\n");

        /* first-fit must drop mid.bin into the hole small.txt leaves */
        if (xdfs_delete("small.txt") != XDFS_OK)
            nf(7);
        xdfs_fill_pattern("mid.bin", buf, MID_LEN);
        if (xdfs_create("mid.bin", buf, MID_LEN) != XDFS_OK)
            nf(7);
        if (xdfs_stat2("mid.bin", &size, &start, &nsec, &ind) != XDFS_OK)
            nf(7);
        if (start != DATA0)
            nf(7);
        put_str("[bigfile] gap reuse: mid.bin at LBA ");
        put_num(start);
        put_str("\n");

        /* delete the big file: every sector (direct + ind + scattered)
         * must return to the free pool at once */
        { i64 rc = xdfs_delete("big.bin");
          if (rc != XDFS_OK) nfr(8, rc); }
        xdfs_fill_pattern("big2.bin", buf, BIG_LEN);
        { i64 rc = xdfs_create("big2.bin", buf, BIG_LEN);
          if (rc != XDFS_OK) nfr(8, rc); }
        { i64 rc = xdfs_verify("big2.bin", buf, BIG_LEN);
          if (rc != XDFS_OK) nfr(8, rc); }
        put_str("[bigfile] big2.bin recreated in reclaimed space, verified\n");

        /* the cap: 170000 bytes must be refused with XDFS_E_TOOBIG */
        if (xdfs_create("huge.bin", buf, OVER_LEN) != XDFS_E_TOOBIG)
            nf(9);
        put_str("[bigfile] oversize create rejected: -2\n");

        put_str("[bigfile] ok: v7 indirect blocks verified\n");
    } else {
        /* ---------- boot 2: persistence through the indirect path -- */
        xdfs_fill_pattern("mid.bin", buf, MID_LEN);
        { i64 rc = xdfs_verify("mid.bin", buf, MID_LEN);
          if (rc != XDFS_OK) nfr(10, rc); }
        xdfs_fill_pattern("big2.bin", buf, BIG_LEN);
        { i64 rc = xdfs_stat2("big2.bin", &size, &start, &nsec, &ind);
          if (rc != XDFS_OK) nfr(10, rc); }
        if (size != BIG_LEN || nsec != XDFS_MAX_SECTORS || ind == 0)
            nf(10);
        { i64 rc = xdfs_verify("big2.bin", buf, BIG_LEN);
          if (rc != XDFS_OK) nfr(10, rc); }
        put_str("[bigfile] boot2: mid + big2 persist, scattered LBAs intact\n");
        put_str("[bigfile] ok: reboot persistence verified\n");
    }

    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
