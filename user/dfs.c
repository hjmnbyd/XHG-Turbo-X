/* XHG Turbo X V0.31 — mini disk filesystem demo (lingguang rewrite).
 * The filesystem core now lives in user/xdfs.h (the user-space
 * library); this demo is a thin consumer showing the v2 flow:
 *   boot1: format, create hello/world/big, delete world, recreate a
 *          small file in the freed gap, create+delete a scratch file
 *   boot2: verify everything (files, delete, placement) survived
 */
#include "xdfs.h"

static u8 fbuf[XDFS_FILE_MAX];

static void fail(u64 code)
{
    put_str("[dfs] FAILED code=");
    put_num(code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, code, 0, 0);
}

static void dfs_create_check(const char *name, u32 len)
{
    xdfs_fill_pattern(name, fbuf, len);
    int r = xdfs_create(name, fbuf, len);
    if (r == XDFS_E_TOOBIG)  fail(15);
    if (r == XDFS_E_NOSPACE) fail(14);
    if (r == XDFS_E_NOSLOT)  fail(5);
    if (r == XDFS_E_EXISTS)  fail(9);   /* fresh boot must not see old files */
    if (r != XDFS_OK)        fail(1);
    if (xdfs_verify(name, fbuf, len) != XDFS_OK)
        fail(8);
    put_str("[dfs] ");
    put_str(name);
    put_str(" created, ");
    put_num(len);
    put_str(" bytes verified\n");
}

static void dfs_load_check(const char *name, u32 len)
{
    u32 size;
    if (xdfs_stat(name, &size, 0, 0) == XDFS_E_MISSING)
        fail(10);                   /* file lost across reboot */
    xdfs_fill_pattern(name, fbuf, len);
    if (size != len)
        fail(6);
    if (xdfs_verify(name, fbuf, len) != XDFS_OK)
        fail(8);
    put_str("[dfs] ");
    put_str(name);
    put_str(" survived reboot, ");
    put_num(len);
    put_str(" bytes verified\n");
}

static void dfs_delete_check(const char *name)
{
    if (xdfs_delete(name) == XDFS_E_MISSING)
        fail(11);                   /* deleting a missing file */
    put_str("[dfs] ");
    put_str(name);
    put_str(" deleted\n");
}

/* the freed gap must be reused at the exact first-fit position */
static void dfs_expect_start(const char *name, u32 lba)
{
    u32 start;
    if (xdfs_stat(name, 0, &start, 0) != XDFS_OK)
        fail(7);
    if (start != lba)
        fail(16);                   /* placement mismatch */
    put_str("[dfs] ");
    put_str(name);
    put_str(" placed in freed gap (LBA ");
    put_num(start);
    put_str(")\n");
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    int fresh = xdfs_probe();
    if (fresh < 0)
        fail(1);
    if (fresh) {
        if (xdfs_format() != XDFS_OK)
            fail(1);
        put_str("[dfs] fresh disk, formatted (XDFS v2)\n");
        dfs_create_check("hello.txt", 1536);   /* 3 sectors  [640,643) */
        dfs_create_check("world.bin", 1000);   /* 2 sectors  [643,645) */
        dfs_create_check("big.bin", 10000);    /* 20 sectors [645,665) */
        dfs_delete_check("world.bin");
        dfs_create_check("small.bin", 512);    /* must land at 643 */
        dfs_expect_start("small.bin", 643);
        dfs_create_check("tmp.dat", 512);      /* lands at 644 */
        dfs_delete_check("tmp.dat");           /* then freed again */
    } else {
        put_str("[dfs] found existing XDFS filesystem\n");
        dfs_load_check("hello.txt", 1536);
        dfs_load_check("small.bin", 512);
        dfs_load_check("big.bin", 10000);
        if (xdfs_stat("tmp.dat", 0, 0, 0) == XDFS_OK)
            fail(13);               /* deletion did not persist */
        put_str("[dfs] tmp.dat absent after reboot (delete persisted)\n");
    }
    if (xdfs_list() != XDFS_OK)
        fail(1);

    put_str("[dfs] ok: disk filesystem verified\n");
    xdfs_sys4(SYS_EXIT, 7, 0, 0);
}
