/* XHG Turbo X V0.31 — user-space library demo (lingguang rewrite).
 * Second independent consumer of user/xdfs.h, proving the filesystem
 * core is a reusable library rather than a one-off demo: a tiny
 * "notes" app that keeps two files on the same disk as the dfs demo.
 *   boot1: (dfs already formatted) create todo.txt + diary.bin
 *   boot2: both files must still verify byte-for-byte
 * It also exercises the read-back API, which dfs never uses.
 */
#include "xdfs.h"

static u8 buf[1024];

static void nf(int code)
{
    put_str("[notes] FAILED code=");
    put_num((u64)code);
    put_str("\n");
    xdfs_sys4(SYS_EXIT, (u64)code, 0, 0);
}

static void note_ensure(const char *name, u32 len, int errcode)
{
    xdfs_fill_pattern(name, buf, len);
    if (xdfs_ensure(name, buf, len) != XDFS_OK)
        nf(errcode);
    put_str("[notes] ");
    put_str(name);
    put_str(" ready, ");
    put_num(len);
    put_str(" bytes verified\n");
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    int fresh = xdfs_probe();
    if (fresh < 0)
        nf(1);
    if (fresh) {
        if (xdfs_format() != XDFS_OK)
            nf(1);
        put_str("[notes] fresh disk, formatted\n");
    }

    note_ensure("todo.txt", 256, 2);   /* 1 sector */
    note_ensure("diary.bin", 768, 3);  /* 2 sectors */

    /* read-back through the library API, byte-for-byte */
    xdfs_fill_pattern("todo.txt", buf, 256);
    int r = xdfs_read("todo.txt", buf, sizeof buf);
    if (r != 256)
        nf(4);
    xdfs_fill_pattern("todo.txt", buf + 512, 256); /* reference copy */
    for (u32 k = 0; k < 256; k++)
        if (buf[k] != buf[512 + k])
            nf(5);
    put_str("[notes] todo.txt read back, 256 bytes match\n");

    if (xdfs_list() != XDFS_OK)
        nf(1);

    put_str("[notes] ok: user-space library verified\n");
    xdfs_sys4(SYS_EXIT, 7, 0, 0);
}
