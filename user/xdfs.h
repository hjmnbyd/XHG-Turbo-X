/* XHG Turbo X V0.31 — XDFS user-space library (header-only).
 * The V0.28-V0.30 disk filesystem, lifted out of the demo into a
 * reusable header any ring-3 program can #include. Built directly on
 * the block device syscalls (DREAD=34 / DWRITE=35), no kernel changes.
 *
 * Layout (XDFS v2):
 *   LBA 512  superblock: magic "XDFS" + u32 version (2)
 *   LBA 513  inode sector: 16 slots x 32 bytes
 *            {name[12]; u32 size; u32 start; u32 nsec; u8 used}
 *   [640,2880) data area: a file owns ceil(size/512) consecutive
 *   sectors, allocated first-fit from the occupancy implied by the
 *   inode table itself — no extra metadata on disk. Delete clears the
 *   used bit; the space is reusable at once. Max file 64 sectors.
 *
 * Every call returns XDFS_OK (0) or a negative XDFS_E_* code; nothing
 * in the library exits or aborts — that is the caller's job.
 */
#ifndef XDFS_H
#define XDFS_H

typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef long i64;

#define SYS_EXIT   1
#define SYS_WRITE  2
#define SYS_DREAD  34
#define SYS_DWRITE 35

#define XDFS_OK         0
#define XDFS_E_IO     (-1)   /* block device read/write failed */
#define XDFS_E_TOOBIG (-2)   /* over the 32 KB cap */
#define XDFS_E_NOSPACE (-3)  /* no contiguous run of free sectors */
#define XDFS_E_NOSLOT (-4)   /* inode table full */
#define XDFS_E_EXISTS (-5)   /* create: name already present */
#define XDFS_E_MISSING (-6)  /* name not found */
#define XDFS_E_RANGE  (-7)   /* read buffer too small */
#define XDFS_E_BADDATA (-8)  /* size or content mismatch */

#define SB_LBA      512
#define INO_LBA     513
#define DATA0       640
#define DATA_END    2880
#define XDFS_MAX_FILES   16
#define XDFS_MAX_SECTORS 64
#define XDFS_FILE_MAX    (XDFS_MAX_SECTORS * 512)

#define INO_SZ    32
#define NAME_OFF  0
#define SIZE_OFF  12
#define START_OFF 16
#define NSEC_OFF  20
#define USED_OFF  24

#define XDFS_API static __attribute__((unused))

XDFS_API i64 xdfs_sys4(u64 nr, u64 a1, u64 a2, u64 a3)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                 : "memory");
    return ret;
}

XDFS_API void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    xdfs_sys4(SYS_WRITE, (u64)s, n, 0);
}

XDFS_API void put_num(u64 v)
{
    char buf[21];
    int i = 20;
    buf[i] = 0;
    if (v == 0) {
        put_str("0");
        return;
    }
    while (v) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    put_str(&buf[i]);
}

static u8 xdfs_sec[512];

XDFS_API int xrd(u32 lba)
{
    return xdfs_sys4(SYS_DREAD, lba, (u64)xdfs_sec, 0) == 0
        ? XDFS_OK : XDFS_E_IO;
}

XDFS_API int xwr(u32 lba)
{
    return xdfs_sys4(SYS_DWRITE, lba, (u64)xdfs_sec, 0) == 0
        ? XDFS_OK : XDFS_E_IO;
}

XDFS_API u32 xrd32(const u8 *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}

XDFS_API void xwr32(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

static int xname_eq(const u8 *slot, const char *name)
{
    for (u32 i = 0; i < 12; i++) {
        u8 a = slot[i];
        u8 b = (u8)(name[i] ? name[i] : 0);
        if (a != b)
            return 0;
        if (a == 0)
            return 1;               /* both ended, whole name matched */
    }
    return 1;                       /* 12 chars, all equal */
}

static void xname_cpy(u8 *slot, const char *name)
{
    for (u32 i = 0; i < 12; i++)
        slot[NAME_OFF + i] = (u8)(name[i] ? name[i] : 0);
}

/* fetch one inode by name; returns slot index or -1 if absent */
static int xino_get(const char *name, u32 *size, u32 *start, u32 *nsec)
{
    if (xrd(INO_LBA) != XDFS_OK)
        return -1;
    for (u32 i = 0; i < XDFS_MAX_FILES; i++) {
        u8 *p = xdfs_sec + i * INO_SZ;
        if (p[USED_OFF] && xname_eq(p, name)) {
            if (size)  *size  = xrd32(p + SIZE_OFF);
            if (start) *start = xrd32(p + START_OFF);
            if (nsec)  *nsec  = xrd32(p + NSEC_OFF);
            return (int)i;
        }
    }
    return -1;
}

/* 1 = no (or incompatible) filesystem on disk, 0 = usable, <0 = I/O */
XDFS_API int xdfs_probe(void)
{
    if (xrd(SB_LBA) != XDFS_OK)
        return XDFS_E_IO;
    return (xdfs_sec[0] == 'X' && xdfs_sec[1] == 'D' &&
            xdfs_sec[2] == 'F' && xdfs_sec[3] == 'S' &&
            xrd32(xdfs_sec + 4) == 2) ? 0 : 1;
}

XDFS_API int xdfs_format(void)
{
    for (u32 k = 0; k < 512; k++)
        xdfs_sec[k] = 0;
    if (xwr(INO_LBA) != XDFS_OK)
        return XDFS_E_IO;
    xdfs_sec[0] = 'X'; xdfs_sec[1] = 'D'; xdfs_sec[2] = 'F'; xdfs_sec[3] = 'S';
    xwr32(xdfs_sec + 4, 2);          /* version 2 */
    return xwr(SB_LBA);
}

/* first-fit contiguous run of nsec free sectors, derived purely from
 * the inode table: walk from DATA0, jump past any overlapping file */
static int xfind_run(u32 nsec, u32 *out)
{
    u32 lba = DATA0;
    while (lba + nsec <= DATA_END) {
        u32 next = lba + nsec;
        int clash = 0;
        if (xrd(INO_LBA) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 i = 0; i < XDFS_MAX_FILES; i++) {
            u8 *p = xdfs_sec + i * INO_SZ;
            if (!p[USED_OFF])
                continue;
            u32 s = xrd32(p + START_OFF);
            u32 n = xrd32(p + NSEC_OFF);
            if (lba < s + n && s < lba + nsec) {
                clash = 1;
                if (s + n > next)
                    next = s + n;
            }
        }
        if (!clash) {
            *out = lba;
            return XDFS_OK;
        }
        lba = next;
    }
    return XDFS_E_NOSPACE;
}

XDFS_API int xdfs_create(const char *name, const u8 *data, u32 len)
{
    if (len > XDFS_FILE_MAX)
        return XDFS_E_TOOBIG;
    if (xino_get(name, 0, 0, 0) >= 0)
        return XDFS_E_EXISTS;
    u32 nsec = (len + 511) / 512;
    u32 start;
    int r = xfind_run(nsec, &start);
    if (r != XDFS_OK)
        return r;
    int slot = -1;
    if (xrd(INO_LBA) != XDFS_OK)
        return XDFS_E_IO;
    for (u32 i = 0; i < XDFS_MAX_FILES; i++)
        if (!xdfs_sec[i * INO_SZ + USED_OFF]) {
            slot = (int)i;
            break;
        }
    if (slot < 0)
        return XDFS_E_NOSLOT;
    for (u32 b = 0; b < nsec; b++) {
        for (u32 k = 0; k < 512; k++) {
            u32 off = b * 512 + k;
            xdfs_sec[k] = off < len ? data[off] : 0;
        }
        if (xwr(start + b) != XDFS_OK)
            return XDFS_E_IO;
    }
    /* inode write */
    if (xrd(INO_LBA) != XDFS_OK)
        return XDFS_E_IO;
    u8 *p = xdfs_sec + slot * INO_SZ;
    xname_cpy(p, name);
    xwr32(p + SIZE_OFF, len);
    xwr32(p + START_OFF, start);
    xwr32(p + NSEC_OFF, nsec);
    p[USED_OFF] = 1;
    if (xwr(INO_LBA) != XDFS_OK)
        return XDFS_E_IO;
    return XDFS_OK;
}

XDFS_API int xdfs_delete(const char *name)
{
    int slot = xino_get(name, 0, 0, 0);
    if (slot < 0)
        return XDFS_E_MISSING;
    if (xrd(INO_LBA) != XDFS_OK)
        return XDFS_E_IO;
    xdfs_sec[slot * INO_SZ + USED_OFF] = 0;
    if (xwr(INO_LBA) != XDFS_OK)
        return XDFS_E_IO;
    if (xino_get(name, 0, 0, 0) >= 0)
        return XDFS_E_BADDATA;      /* still visible after delete */
    return XDFS_OK;
}

/* size (and optionally start/nsec) of a file, XDFS_E_MISSING if absent */
XDFS_API int xdfs_stat(const char *name, u32 *size, u32 *start, u32 *nsec)
{
    if (xino_get(name, size, start, nsec) < 0)
        return XDFS_E_MISSING;
    return XDFS_OK;
}

/* read the whole file into buf (max bytes); returns file size */
XDFS_API int xdfs_read(const char *name, u8 *buf, u32 max)
{
    u32 size, start, nsec;
    int r = xdfs_stat(name, &size, &start, &nsec);
    if (r != XDFS_OK)
        return r;
    if (size > max)
        return XDFS_E_RANGE;
    for (u32 b = 0; b < nsec; b++) {
        if (xrd(start + b) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < 512; k++) {
            u32 off = b * 512 + k;
            if (off < size)
                buf[off] = xdfs_sec[k];
        }
    }
    return (int)size;
}

/* byte-for-byte compare against the caller's expected content */
XDFS_API int xdfs_verify(const char *name, const u8 *data, u32 len)
{
    u32 size, start, nsec;
    int r = xdfs_stat(name, &size, &start, &nsec);
    if (r != XDFS_OK)
        return r;
    if (size != len || nsec != (len + 511) / 512)
        return XDFS_E_BADDATA;
    for (u32 b = 0; b < nsec; b++) {
        if (xrd(start + b) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < 512 && b * 512 + k < len; k++)
            if (data[b * 512 + k] != xdfs_sec[k])
                return XDFS_E_BADDATA;
    }
    return XDFS_OK;
}

/* create if absent, verify if present — reboot-aware convenience */
XDFS_API int xdfs_ensure(const char *name, const u8 *data, u32 len)
{
    if (xino_get(name, 0, 0, 0) >= 0)
        return xdfs_verify(name, data, len);
    return xdfs_create(name, data, len);
}

/* deterministic pattern: pure function of the name */
XDFS_API void xdfs_fill_pattern(const char *name, u8 *buf, u32 len)
{
    u32 h = 0;
    for (u32 i = 0; name[i]; i++)
        h = h * 131 + name[i];
    for (u32 k = 0; k < len; k++)
        buf[k] = (u8)(k * 13 + h);
}

XDFS_API int xdfs_list(void)
{
    if (xrd(INO_LBA) != XDFS_OK)
        return XDFS_E_IO;
    put_str("[xdfs] directory:");
    for (u32 i = 0; i < XDFS_MAX_FILES; i++) {
        u8 *p = xdfs_sec + i * INO_SZ;
        if (!p[USED_OFF])
            continue;
        put_str(" ");
        put_str((const char *)(p + NAME_OFF));
        put_str("(");
        put_num(xrd32(p + SIZE_OFF));
        put_str("B)");
    }
    put_str("\n");
    return XDFS_OK;
}

#endif /* XDFS_H */
