/* XHG Turbo X V0.26 — in-kernel ram filesystem (lingguang rewrite).
 * A toy hierarchical store: 16 entries, 12-byte component names,
 * 1024-byte file contents, all backed by BSS — everything is lost on
 * reboot, which is the point of a ramfs.
 *
 * V0.26 adds real directory semantics: entries form a tree via a
 * parent index (0xFF = root). FSAVE/FLOAD/FDEL take slash-separated
 * paths and resolve them component by component; FMKDIR creates
 * directories; FLSBUF copies a directory's children into a user
 * buffer as fixed 32-byte records (name[12] + len + is_dir). A
 * directory can only be removed when empty. Flat names without a
 * slash keep working — they are root children, exactly as before.
 */
#include "xhg.h"

#define RAMFS_FILES 16
#define RAMFS_NAME  12
#define RAMFS_SIZE  1024
#define RAMFS_ROOT  0xFF        /* parent code of root children */
#define RAMFS_PATH_MAX 128      /* bound for path scanning */

struct ramfile {
    u8  used;
    u8  is_dir;                 /* V0.26: directory entry */
    u8  parent;                 /* V0.26: slot of parent dir / RAMFS_ROOT */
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

/* V0.26: compare a stored name against a path component that is NOT
 * NUL-terminated (it runs inside the path, followed by '/' or end).
 * The stored name must be exactly comp_len long. */
static int name_eq_n(const char *a, const char *comp, int comp_len)
{
    for (int c = 0; c < comp_len; c++)
        if (a[c] != comp[c])
            return 0;
    return a[comp_len] == 0;
}

/* V0.26: split path into parent prefix and leaf component (the last
 * one, at the final slash). Returns the leaf length (>= 0) and sets
 * *leaf to its start; prefix runs from path to *prefix_end (empty
 * for flat names). -1 on malformed paths (empty path, empty
 * component, trailing slash, component too long, path too long). */
static int split_leaf(const char *path, const char **leaf,
                      const char **prefix_end)
{
    int total = 0;
    while (path[total] && total < RAMFS_PATH_MAX)
        total++;
    if (path[total] != 0)
        return -1;              /* path longer than the bound */
    if (total == 0)
        return -1;              /* empty path */
    int last = -1;              /* index of the final slash */
    int comp = 0;               /* current component length */
    for (int i = 0; i < total; i++) {
        if (path[i] == '/') {
            if (comp == 0 || comp > RAMFS_NAME)
                return -1;      /* empty or oversized component */
            comp = 0;
            last = i;
        } else {
            comp++;
        }
    }
    if (comp == 0 || comp > RAMFS_NAME)
        return -1;              /* trailing slash or oversized leaf */
    *leaf = path + last + 1;
    *prefix_end = (last < 0) ? path : path + last;  /* prefix excludes the slash */
    return comp;
}

/* V0.26: walk a directory path from the root, component by
 * component. Returns the dir slot index, RAMFS_ROOT for the root
 * itself (empty path), or -1 when any component is missing or is a
 * plain file. */
static int walk_dir(const char *path)
{
    int cur = RAMFS_ROOT;
    const char *p = path;
    if (p == 0)
        return RAMFS_ROOT;
    while (*p) {
        const char *comp = p;
        int n = 0;
        while (comp[n] && comp[n] != '/' && n < RAMFS_PATH_MAX)
            n++;
        if (n == 0 || n > RAMFS_NAME)
            return -1;
        int next = -1;
        for (int i = 0; i < RAMFS_FILES; i++) {
            if (!files[i].used || !files[i].is_dir ||
                files[i].parent != (u8)cur)
                continue;
            if (name_eq_n(files[i].name, comp, n)) {
                next = i;
                break;
            }
        }
        if (next < 0)
            return -1;
        cur = next;
        p = comp + n;
        if (*p == '/') {
            p++;
            if (*p == 0)
                return -1;      /* trailing slash: empty component */
        }
    }
    return cur;
}

/* V0.26: find a child entry by name under a given parent. */
static int find_child(int parent, const char *name, int want_dir)
{
    for (int i = 0; i < RAMFS_FILES; i++) {
        if (!files[i].used || files[i].parent != (u8)parent ||
            files[i].is_dir != (u8)want_dir)
            continue;
        if (name_eq(files[i].name, name))
            return i;
    }
    return -1;
}

static int alloc_slot(void)
{
    for (int i = 0; i < RAMFS_FILES; i++)
        if (!files[i].used)
            return i;
    return -1;
}

static void set_name(int slot, const char *name, int n)
{
    for (int c = 0; c < RAMFS_NAME; c++)
        files[slot].name[c] = (c < n) ? name[c] : 0;
}

i64 ramfs_mkdir(const char *path)
{
    if (path == 0)
        return -1;
    const char *leaf;
    const char *prefix_end;
    int n = split_leaf(path, &leaf, &prefix_end);
    if (n < 0)
        return -1;

    char prefix[RAMFS_PATH_MAX];
    int plen = prefix_end - path;
    for (int c = 0; c < plen; c++)
        prefix[c] = path[c];
    prefix[plen] = 0;
    int parent = walk_dir(prefix);
    if (parent < 0)
        return -1;
    if (find_child(parent, leaf, 1) >= 0 ||
        find_child(parent, leaf, 0) >= 0)
        return -1;              /* name already taken */

    int i = alloc_slot();
    if (i < 0)
        return -1;
    files[i].used = 1;
    files[i].is_dir = 1;
    files[i].parent = (u8)parent;
    files[i].len = 0;
    set_name(i, leaf, n);
    return 0;
}

i64 ramfs_save(const char *name, const u8 *buf, u64 len)
{
    if (name == 0 || buf == 0 || len > RAMFS_SIZE)
        return -1;
    const char *leaf;
    const char *prefix_end;
    int n = split_leaf(name, &leaf, &prefix_end);
    if (n < 0)
        return -1;

    char prefix[RAMFS_PATH_MAX];
    int plen = prefix_end - name;
    for (int c = 0; c < plen; c++)
        prefix[c] = name[c];
    prefix[plen] = 0;
    int parent = walk_dir(prefix);
    if (parent < 0)
        return -1;
    if (find_child(parent, leaf, 1) >= 0)
        return -1;              /* a directory holds the name */

    int i = find_child(parent, leaf, 0);
    if (i < 0) {
        i = alloc_slot();
        if (i < 0)
            return -1;          /* table full */
        files[i].used = 1;
        files[i].is_dir = 0;
        files[i].parent = (u8)parent;
        set_name(i, leaf, n);
    }
    files[i].len = len;
    for (u64 k = 0; k < len; k++)
        files[i].data[k] = buf[k];
    return 0;
}

i64 ramfs_load(const char *name, u8 *buf, u64 max)
{
    if (name == 0 || buf == 0)
        return -1;
    const char *leaf;
    const char *prefix_end;
    int n = split_leaf(name, &leaf, &prefix_end);
    if (n < 0)
        return -1;

    char prefix[RAMFS_PATH_MAX];
    int plen = prefix_end - name;
    for (int c = 0; c < plen; c++)
        prefix[c] = name[c];
    prefix[plen] = 0;
    int parent = walk_dir(prefix);
    if (parent < 0)
        return -1;
    int i = find_child(parent, leaf, 0);
    if (i < 0)
        return -1;

    u64 k = files[i].len < max ? files[i].len : max;
    for (u64 b = 0; b < k; b++)
        buf[b] = files[i].data[b];
    return (i64)k;
}

/* V0.11: remove an entry by path. V0.26: directories must be empty;
 * 0 on success, -1 when absent or not empty. */
i64 ramfs_del(const char *name)
{
    if (name == 0)
        return -1;
    const char *leaf;
    const char *prefix_end;
    int n = split_leaf(name, &leaf, &prefix_end);
    if (n < 0)
        return -1;

    char prefix[RAMFS_PATH_MAX];
    int plen = prefix_end - name;
    for (int c = 0; c < plen; c++)
        prefix[c] = name[c];
    prefix[plen] = 0;
    int parent = walk_dir(prefix);
    if (parent < 0)
        return -1;

    int i = find_child(parent, leaf, 0);
    if (i < 0) {
        i = find_child(parent, leaf, 1);
        if (i < 0)
            return -1;
        for (int k = 0; k < RAMFS_FILES; k++)
            if (files[k].used && files[k].parent == (u8)i)
                return -1;      /* directory not empty */
    }
    files[i].used = 0;
    files[i].len = 0;
    return 0;
}

/* V0.26: list a directory into a user buffer. Each record is
 * { char name[RAMFS_NAME]; u64 len; u64 is_dir; } (32 bytes with
 * natural padding). dirpath 0 or "" lists the root. Returns the
 * number of records written; the buffer must hold them all. */
i64 ramfs_list(const char *dirpath, void *buf, u64 max)
{
    if (buf == 0)
        return -1;
    int dir = walk_dir(dirpath);
    if (dir < 0)
        return -1;

    struct dirent_rec {
        char name[RAMFS_NAME];
        u64  len;
        u64  is_dir;
    } *out = (struct dirent_rec *)buf;

    u64 recsize = sizeof(struct dirent_rec);
    u64 cap = max / recsize;
    int count = 0;
    for (int i = 0; i < RAMFS_FILES; i++) {
        if (!files[i].used || files[i].parent != (u8)dir)
            continue;
        if ((u64)count >= cap)
            return -1;          /* buffer too small: refuse silently */
        for (int c = 0; c < RAMFS_NAME; c++)
            out[count].name[c] = files[i].name[c];
        out[count].len = files[i].len;
        out[count].is_dir = files[i].is_dir;
        count++;
    }
    return (i64)count;
}

void ramfs_ls(void)
{
    int count = 0;
    for (int i = 0; i < RAMFS_FILES; i++) {
        if (!files[i].used || files[i].parent != RAMFS_ROOT)
            continue;
        console_puts("  ");
        for (int c = 0; c < RAMFS_NAME && files[i].name[c]; c++)
            console_putc(files[i].name[c]);
        if (files[i].is_dir)
            console_putc('/');
        console_puts("  ");
        console_puthex(files[i].len);
        console_puts(files[i].is_dir ? "  <dir>\n" : " bytes\n");
        count++;
    }
    console_puts(count == 1 ? "  1 entry\n" : "  ");
    if (count != 1) {
        console_puthex((u64)count);
        console_puts(" entries\n");
    }
}
