/* XHG Turbo X V0.34 — directory demo (lingguang rewrite).
 * Exercises XDFS v4 directories: inodes gain a type byte and a parent
 * pointer, directories occupy no data sectors, and every path API
 * resolves slash-separated paths through the parent chain.
 *   boot1 (build): mkdir docs, mkdir docs/sub, reject duplicate mkdir
 *     (-5), reject a file under a missing directory (-6), create files
 *     in the root and two nested directories (deep.bin 70000 B =
 *     64 direct + 73 scattered sectors, verified through the indirect
 *     path under a subdirectory), list the root and both directories,
 *     and refuse to delete the non-empty docs directory (-9).
 *   boot2 (verify): all three files must still verify — the parent
 *     pointers and scattered LBAs live on disk.
 * Exits 0 with "[dirs] ok: ..." on success.
 */
#include "xdfs.h"

#define SYS_BRK 12

#define TOP_LEN   1024u
#define REP_LEN   3000u
#define DEEP_LEN  70000u   /* 137 sectors: 64 direct + 73 scattered */

static void nf(int code)
{
    put_str("[dirs] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static u8 *bigbuf(void)
{
    i64 base = xdfs_sys4(SYS_BRK, 0, 0, 0);
    if (base <= 0)
        nf(1);
    i64 nb = xdfs_sys4(SYS_BRK, (u64)base + DEEP_LEN + 64, 0, 0);
    if (nb < base + DEEP_LEN + 64)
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
        if (xdfs_format() != XDFS_OK)
            nf(4);
        put_str("[dirs] formatted v4\n");
    }

    /* mode switch: OK = build (boot 1), E_EXISTS = verify (boot 2) */
    int r = xdfs_mkdir("docs");
    if (r == XDFS_E_EXISTS) {
        /* ---------- boot 2: persistence through the parent chain --- */
        xdfs_fill_pattern("top.txt", buf, TOP_LEN);
        if (xdfs_verify("top.txt", buf, TOP_LEN) != XDFS_OK)
            nf(10);
        xdfs_fill_pattern("report.txt", buf, REP_LEN);
        if (xdfs_verify("docs/report.txt", buf, REP_LEN) != XDFS_OK)
            nf(10);
        xdfs_fill_pattern("deep.bin", buf, DEEP_LEN);
        if (xdfs_verify("docs/sub/deep.bin", buf, DEEP_LEN) != XDFS_OK)
            nf(10);
        if (xdfs_stat2("docs/sub/deep.bin", &size, &start, &nsec, &ind) != XDFS_OK)
            nf(10);
        if (size != DEEP_LEN || nsec != XDFS_MAX_SECTORS || ind == 0)
            nf(10);
        put_str("[dirs] boot2: top + report + deep persist, ");
        put_str("scattered LBAs intact under subdirs\n");
        put_str("[dirs] ok: reboot persistence verified\n");
        xdfs_sys4(SYS_EXIT, 0, 0, 0);
    }
    if (r != XDFS_OK)
        nf(5);

    /* ---------- boot 1: build and verify ---------- */
    put_str("[dirs] mkdir docs ok\n");

    if (xdfs_mkdir("docs/sub") != XDFS_OK)
        nf(6);
    put_str("[dirs] mkdir docs/sub ok: nested directory\n");

    if (xdfs_mkdir("docs") != XDFS_E_EXISTS)
        nf(7);
    put_str("[dirs] duplicate mkdir rejected: -5\n");

    if (xdfs_create("docs/missing/f.txt", buf, 16) != XDFS_E_MISSING)
        nf(8);
    put_str("[dirs] create under missing dir rejected: -6\n");

    xdfs_fill_pattern("top.txt", buf, TOP_LEN);
    if (xdfs_create("top.txt", buf, TOP_LEN) != XDFS_OK)
        nf(9);
    xdfs_fill_pattern("report.txt", buf, REP_LEN);
    if (xdfs_create("docs/report.txt", buf, REP_LEN) != XDFS_OK)
        nf(9);
    xdfs_fill_pattern("deep.bin", buf, DEEP_LEN);
    if (xdfs_create("docs/sub/deep.bin", buf, DEEP_LEN) != XDFS_OK)
        nf(9);
    if (xdfs_stat2("docs/sub/deep.bin", &size, &start, &nsec, &ind) != XDFS_OK)
        nf(9);
    if (size != DEEP_LEN || nsec != XDFS_MAX_SECTORS || ind == 0)
        nf(9);
    put_str("[dirs] deep.bin: 70000B under docs/sub, direct 64 + scattered 73");
    put_str(" sectors, ind block LBA ");
    put_num(ind);
    put_str("\n");

    xdfs_fill_pattern("report.txt", buf, REP_LEN);
    if (xdfs_verify("docs/report.txt", buf, REP_LEN) != XDFS_OK)
        nf(11);
    xdfs_fill_pattern("deep.bin", buf, DEEP_LEN);
    if (xdfs_verify("docs/sub/deep.bin", buf, DEEP_LEN) != XDFS_OK)
        nf(11);
    put_str("[dirs] deep.bin verified: indirect under subdir\n");

    if (xdfs_list() != XDFS_OK)
        nf(12);
    if (xdfs_list_at("docs") != XDFS_OK)
        nf(12);
    if (xdfs_list_at("docs/sub") != XDFS_OK)
        nf(12);

    if (xdfs_delete("docs") != XDFS_E_NOTEMPTY)
        nf(13);
    put_str("[dirs] delete non-empty dir rejected: -9\n");

    put_str("[dirs] ok: v4 directories verified\n");
    xdfs_sys4(SYS_EXIT, 0, 0, 0);
}
