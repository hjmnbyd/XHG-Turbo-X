/* XHG Turbo X V0.11 — in-kernel ram filesystem (lingguang rewrite).
 * A toy flat store: 16 files, 12-byte names, 1024-byte contents, all
 * backed by BSS — everything is lost on reboot, which is the point of
 * a ramfs. FSAVE overwrites an existing file with the same name or
 * takes the next free slot; FLOAD copies min(len, max) bytes back;
 * FDEL (V0.11) frees a slot by name. The kernel prints the listing
 * for FLS directly on the console.
 */
#include "xhg.h"

#define RAMFS_FILES 16
#define RAMFS_NAME  12
#define RAMFS_SIZE  1024

struct ramfile {
    u8  used;
    char name[RAMFS_NAME];      /* NUL-padded, not necessarily terminated */
    u64 len;
    u8  data[RAMFS_SIZE];
};

static struct ramfile files[RAMFS_FILES];

static int name_eq(const char *a, const char *b)
{
    for (int i = 0; i < RAMFS_NAME; i++) {
        if (a[i] != b[i])
            return 0;
        if (a[i] == 0)
            return 1;
    }
    return 1;                    /* full 12 bytes, all equal */
}

static int find_file(const char *name)
{
    for (int i = 0; i < RAMFS_FILES; i++)
        if (files[i].used && name_eq(files[i].name, name))
            return i;
    return -1;
}

i64 ramfs_save(const char *name, const u8 *buf, u64 len)
{
    if (name == 0 || buf == 0 || len > RAMFS_SIZE)
        return -1;

    int i = find_file(name);
    if (i < 0) {
        for (i = 0; i < RAMFS_FILES; i++)
            if (!files[i].used)
                break;
        if (i == RAMFS_FILES)
            return -1;           /* table full */
        files[i].used = 1;
        for (int c = 0; c < RAMFS_NAME; c++)
            files[i].name[c] = name[c];   /* stops at the NUL */
    }
    files[i].len = len;
    for (u64 n = 0; n < len; n++)
        files[i].data[n] = buf[n];
    return 0;
}

i64 ramfs_load(const char *name, u8 *buf, u64 max)
{
    if (name == 0 || buf == 0)
        return -1;

    int i = find_file(name);
    if (i < 0)
        return -1;

    u64 n = files[i].len < max ? files[i].len : max;
    for (u64 k = 0; k < n; k++)
        buf[k] = files[i].data[k];
    return (i64)n;
}

/* V0.11: remove a file by name. 0 on success, -1 when absent. */
i64 ramfs_del(const char *name)
{
    if (name == 0)
        return -1;
    int i = find_file(name);
    if (i < 0)
        return -1;
    files[i].used = 0;
    files[i].len = 0;
    return 0;
}

void ramfs_ls(void)
{
    int count = 0;
    for (int i = 0; i < RAMFS_FILES; i++) {
        if (!files[i].used)
            continue;
        console_puts("  ");
        for (int c = 0; c < RAMFS_NAME && files[i].name[c]; c++)
            console_putc(files[i].name[c]);
        console_puts("  ");
        console_puthex(files[i].len);
        console_puts(" bytes\n");
        count++;
    }
    console_puts(count == 1 ? "  1 file\n" : "  ");
    if (count != 1) {
        console_puthex((u64)count);
        console_puts(" files\n");
    }
}
