/* XHG Turbo X V0.37 — XDFS user-space library (header-only).
 * The V0.28-V0.30 disk filesystem, lifted out of the demo into a
 * reusable header any ring-3 program can #include. Built directly on
 * the block device syscalls (DREAD=34 / DWRITE=35), no kernel changes.
 *
 * Layout (XDFS v7 — V0.45 superblock relocation, kernel window doubled):
 *   LBA 1278  superblock: magic "XDFS" + u32 version (7)
 *   LBA 1279-1280  inode area (v6): 32 slots x 32 bytes
 *            {name[12]; u32 size; u32 start; u32 nsec; u8 used;
 *             u32 ind; u8 type; u8 parent}
 *            type = XDFS_T_FILE or XDFS_T_DIR; parent = parent
 *            directory's slot (XDFS_ROOT for root entries).
 *   [1281,2880) data area.
 *   Directories occupy no data sectors: membership is derived from
 *   the parent pointers alone, so the occupancy logic is unchanged.
 *   Small files (<= 64 sectors): one contiguous run, exactly like v2.
 *   Large files: a 64-sector contiguous direct run plus up to 256
 *   extra sectors allocated one by one; their LBAs are listed (u16
 *   each, 0-terminated) in the file's indirect block. Max file
 *   64 + 256 = 320 sectors = 160 KB.
 *   Occupancy is still derived from the inode table alone: direct
 *   runs live in the inodes, and every indirect sector is reachable
 *   through its file's ind pointer — no extra on-disk metadata.
 *   Delete clears the used bit; all of the file's sectors (direct,
 *   indirect block, scattered) are reusable at once. Directories are
 *   addressed by slash-separated paths; deleting a non-empty
 *   directory is refused with XDFS_E_NOTEMPTY.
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
#define SYS_DREADS  39           /* V0.46: multi-sector read */
#define SYS_DWRITES 40           /* V0.46: multi-sector write */

#define XDFS_OK         0
#define XDFS_E_IO     (-1)   /* block device read/write failed */
#define XDFS_E_TOOBIG (-2)   /* over the 160 KB cap */
#define XDFS_E_NOSPACE (-3)  /* no free sectors left for the file */
#define XDFS_E_NOSLOT (-4)   /* inode table full */
#define XDFS_E_EXISTS (-5)   /* create: name already present */
#define XDFS_E_MISSING (-6)  /* name not found */
#define XDFS_E_RANGE  (-7)   /* read buffer too small */
#define XDFS_E_BADDATA (-8)  /* size or content mismatch */
#define XDFS_E_NOTEMPTY (-9) /* delete: directory still has entries */
#define XDFS_E_CYCLE (-10)   /* rename: directory moved into itself */

#define SB_LBA      1278           /* v7: kernel window doubled (V0.45) */
#define INO_LBA     1279
#define INO_SECS    2              /* inode area is LBA 1279..1280 */
#define INO_PER_SEC 16
#define DATA0       1281
#define DATA_END    2880
#define XDFS_MAX_FILES   (INO_SECS * INO_PER_SEC)   /* 32 slots since v6 */
#define XDFS_MAX_SECTORS 64      /* direct run cap */
#define XDFS_IND_MAX     256     /* scattered sectors per indirect block */
#define XDFS_FILE_MAX    ((XDFS_MAX_SECTORS + XDFS_IND_MAX) * 512)

#define INO_SZ    32
#define NAME_OFF  0
#define SIZE_OFF  12
#define START_OFF 16
#define NSEC_OFF  20
#define USED_OFF  24
#define IND_OFF   25             /* u32: indirect block LBA, 0 = none */
#define TYPE_OFF  29             /* u8: XDFS_T_FILE or XDFS_T_DIR */
#define PARENT_OFF 30            /* u8: parent dir slot, XDFS_ROOT = root */
#define XDFS_T_FILE 0
#define XDFS_T_DIR  1
#define XDFS_ROOT   0xFF         /* on-disk parent value for root entries */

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
static u8 xdfs_ind[512];

/* V0.46: write-combining staging buffer. Whole-sector runs are
 * composed here and pushed with one multi-sector command (one FLUSH
 * per XDFS_WCHUNK sectors instead of one per sector). */
#define XDFS_WCHUNK 8
static u8 xdfs_wst[XDFS_WCHUNK * 512];

/* V0.47: read staging buffer for verify. Whole-sector chunks are read
 * here before the byte-for-byte comparison (verify cannot read straight
 * into the caller's buffer — it holds the expected content). */
#define XDFS_RCHUNK XDFS_WCHUNK
static u8 xdfs_rst[XDFS_RCHUNK * 512];

/* v6: slot -> its sector and in-sector byte offset. A scan leaves the
 * slot's own sector in xdfs_sec, indexed by slot % INO_PER_SEC. */
static u32 xino_sec(u32 slot)        { return INO_LBA + slot / INO_PER_SEC; }
static u32 xino_off(u32 slot)        { return (slot % INO_PER_SEC) * INO_SZ; }

/* occupancy bitmap over [0, DATA_END), rebuilt from the inode table */
#define OCC_BYTES ((DATA_END + 7) / 8)
static u8 xdfs_occ[OCC_BYTES];
/* scattered LBA stash used while creating one large file */
static u32 xdfs_scat[XDFS_IND_MAX];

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

/* V0.46: multi-sector variants. The caller guarantees the buffer is
 * n*512 bytes and the n LBAs are physically contiguous. */
XDFS_API int xrdn(u32 lba, u8 *buf, u32 n)
{
    return xdfs_sys4(SYS_DREADS, lba, (u64)buf, n) == 0
        ? XDFS_OK : XDFS_E_IO;
}

XDFS_API int xwrn(u32 lba, const u8 *buf, u32 n)
{
    return xdfs_sys4(SYS_DWRITES, lba, (u64)buf, n) == 0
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
    u32 i = 0;
    for (; i < 12 && name[i]; i++)
        slot[NAME_OFF + i] = (u8)name[i];
    for (; i < 12; i++)
        slot[NAME_OFF + i] = 0;
}

/* fetch one inode by name under a parent dir; returns slot index,
 * -1 if absent, -2 on I/O error. parent -1 means the root. */
static int xino_find(const char *name, int parent, u32 *size, u32 *start,
                     u32 *nsec, u32 *ind, u8 *type)
{
    u8 want = parent < 0 ? (u8)XDFS_ROOT : (u8)parent;
    for (u32 sc = 0; sc < INO_SECS; sc++) {
        if (xrd(INO_LBA + sc) != XDFS_OK)
            return -2;
        for (u32 i = 0; i < INO_PER_SEC; i++) {
            u8 *p = xdfs_sec + i * INO_SZ;
            if (p[USED_OFF] && p[PARENT_OFF] == want && xname_eq(p, name)) {
                if (size)  *size  = xrd32(p + SIZE_OFF);
                if (start) *start = xrd32(p + START_OFF);
                if (nsec)  *nsec  = xrd32(p + NSEC_OFF);
                if (ind)   *ind   = xrd32(p + IND_OFF);
                if (type)  *type  = p[TYPE_OFF];
                return (int)(sc * INO_PER_SEC + i);
            }
        }
    }
    return -1;
}

/* extract the first path component; length or -1 if over 12 chars */
static int xcomp(const char *path, char *out)
{
    u32 n = 0;
    while (path[n] && path[n] != '/') {
        if (n >= 12)
            return -1;
        out[n] = path[n];
        n++;
    }
    out[n] = 0;
    return (int)n;
}

/* split a path into its parent directory slot (-1 = root) and the
 * final component. E_MISSING if an intermediate component is absent
 * or not a directory, E_RANGE if a component exceeds 12 chars. */
static int xsplit(const char *path, int *dir, char *name_out)
{
    int cur = -1;
    const char *p = path;
    char comp[13];
    for (;;) {
        int n = xcomp(p, comp);
        if (n < 0)
            return XDFS_E_RANGE;
        p += n;
        if (*p == 0) {                /* last component */
            if (n == 0)
                return XDFS_E_MISSING;
            *dir = cur;
            for (int i = 0; i <= n; i++)
                name_out[i] = comp[i];
            return XDFS_OK;
        }
        p++;                          /* skip '/' */
        if (n == 0)
            return XDFS_E_MISSING;    /* empty component ('//') */
        int s = xino_find(comp, cur, 0, 0, 0, 0, 0);
        if (s == -2)
            return XDFS_E_IO;
        if (s < 0)
            return XDFS_E_MISSING;
        if (xdfs_sec[xino_off(s) + TYPE_OFF] != XDFS_T_DIR)
            return XDFS_E_MISSING;    /* file used as a directory */
        cur = s;
    }
}

/* resolve a whole path to its inode; returns slot index (>= 0) with
 * optional attributes, or a negative XDFS_E_* code */
static int xlookup(const char *path, u32 *size, u32 *start,
                   u32 *nsec, u32 *ind, u8 *type)
{
    int dir;
    char name[13];
    int r = xsplit(path, &dir, name);
    if (r != XDFS_OK)
        return r;
    int s = xino_find(name, dir, size, start, nsec, ind, type);
    if (s == -2)
        return XDFS_E_IO;
    if (s < 0)
        return XDFS_E_MISSING;
    return s;
}

/* 1 = no (or incompatible) filesystem on disk, 0 = usable, <0 = I/O */
XDFS_API int xdfs_probe(void)
{
    if (xrd(SB_LBA) != XDFS_OK)
        return XDFS_E_IO;
    return (xdfs_sec[0] == 'X' && xdfs_sec[1] == 'D' &&
            xdfs_sec[2] == 'F' && xdfs_sec[3] == 'S' &&
            xrd32(xdfs_sec + 4) == 7) ? 0 : 1;
}

XDFS_API int xdfs_format(void)
{
    for (u32 sc = 0; sc < INO_SECS; sc++) {
        for (u32 k = 0; k < 512; k++)
            xdfs_sec[k] = 0;
        if (xwr(INO_LBA + sc) != XDFS_OK)
            return XDFS_E_IO;
    }
    xdfs_sec[0] = 'X'; xdfs_sec[1] = 'D'; xdfs_sec[2] = 'F'; xdfs_sec[3] = 'S';
    xwr32(xdfs_sec + 4, 7);          /* version 7 */
    return xwr(SB_LBA);
}

/* --- occupancy bitmap ----------------------------------------------- */

static void occ_set(u32 lba)
{
    xdfs_occ[lba >> 3] |= (u8)(1u << (lba & 7));
}

static int occ_get(u32 lba)
{
    return (xdfs_occ[lba >> 3] >> (lba & 7)) & 1;
}

/* rebuild the bitmap from the committed inode table: direct runs,
 * plus every indirect block and its scattered sectors */
static int xocc_build(void)
{
    u32 st[XDFS_MAX_FILES], ns[XDFS_MAX_FILES], in[XDFS_MAX_FILES];
    u8  used[XDFS_MAX_FILES];

    for (u32 sc = 0; sc < INO_SECS; sc++) {
        if (xrd(INO_LBA + sc) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 i = 0; i < INO_PER_SEC; i++) {
            u32 k = sc * INO_PER_SEC + i;
            u8 *p = xdfs_sec + i * INO_SZ;
            used[k] = p[USED_OFF];
            st[k] = xrd32(p + START_OFF);
            ns[k] = xrd32(p + NSEC_OFF);
            in[k] = xrd32(p + IND_OFF);
        }
    }
    for (u32 k = 0; k < OCC_BYTES; k++)
        xdfs_occ[k] = 0;
    for (u32 i = 0; i < XDFS_MAX_FILES; i++) {
        if (!used[i])
            continue;
        for (u32 b = 0; b < ns[i]; b++)
            occ_set(st[i] + b);
        if (in[i]) {
            occ_set(in[i]);
            if (xrd(in[i]) != XDFS_OK)
                return XDFS_E_IO;
            for (u32 k = 0; k < XDFS_IND_MAX; k++) {
                u32 lba = (u32)xdfs_sec[k * 2] |
                          ((u32)xdfs_sec[k * 2 + 1] << 8);
                if (!lba)
                    break;
                occ_set(lba);
            }
        }
    }
    return XDFS_OK;
}

/* first-fit contiguous run of nsec free sectors on the bitmap */
static int xfind_run(u32 nsec, u32 *out)
{
    u32 lba = DATA0;
    while (lba + nsec <= DATA_END) {
        u32 b = 0;
        while (b < nsec && !occ_get(lba + b))
            b++;
        if (b == nsec) {
            *out = lba;
            return XDFS_OK;
        }
        lba += b + 1;
    }
    return XDFS_E_NOSPACE;
}

/* take one free sector for the scattered tail (marks the bitmap) */
static int xalloc_one(u32 *out)
{
    for (u32 lba = DATA0; lba < DATA_END; lba++) {
        if (!occ_get(lba)) {
            occ_set(lba);
            *out = lba;
            return XDFS_OK;
        }
    }
    return XDFS_E_NOSPACE;
}

XDFS_API int xdfs_create(const char *path, const u8 *data, u32 len)
{
    if (len > XDFS_FILE_MAX)
        return XDFS_E_TOOBIG;
    int dir;
    char name[13];
    int xs = xsplit(path, &dir, name);
    if (xs != XDFS_OK)
        return xs;
    if (xino_find(name, dir, 0, 0, 0, 0, 0) >= 0)
        return XDFS_E_EXISTS;
    u32 total = (len + 511) / 512;
    u32 dsec = total > XDFS_MAX_SECTORS ? XDFS_MAX_SECTORS : total;
    u32 nind = total - dsec;        /* scattered tail sectors */
    if (nind > XDFS_IND_MAX)
        return XDFS_E_TOOBIG;
    int has_ind = nind > 0;

    int r = xocc_build();
    if (r != XDFS_OK)
        return r;
    u32 start;
    r = xfind_run(dsec, &start);
    if (r != XDFS_OK)
        return r;
    for (u32 b = 0; b < dsec; b++)
        occ_set(start + b);
    u32 ind_lba = 0;
    if (has_ind) {
        r = xalloc_one(&ind_lba);
        if (r != XDFS_OK)
            return r;
        for (u32 k = 0; k < nind; k++) {
            r = xalloc_one(&xdfs_scat[k]);
            if (r != XDFS_OK)
                return r;
        }
    }

    int slot = -1;
    for (u32 sc = 0; sc < INO_SECS && slot < 0; sc++) {
        if (xrd(INO_LBA + sc) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 i = 0; i < INO_PER_SEC; i++)
            if (!xdfs_sec[i * INO_SZ + USED_OFF]) {
                slot = (int)(sc * INO_PER_SEC + i);
                break;
            }
    }
    if (slot < 0)
        return XDFS_E_NOSLOT;

    /* direct run: chunked multi-sector writes (V0.46) — full chunks
     * go straight from the caller's buffer, the tail chunk is staged
     * with zero padding past len; one FLUSH per chunk */
    for (u32 b = 0; b < dsec; ) {
        u32 n = dsec - b;
        if (n > XDFS_WCHUNK)
            n = XDFS_WCHUNK;
        if ((b + n) * 512 <= len) {
            if (xwrn(start + b, data + b * 512, n) != XDFS_OK)
                return XDFS_E_IO;
        } else {
            for (u32 k = 0; k < n * 512; k++) {
                u32 off = b * 512 + k;
                xdfs_wst[k] = off < len ? data[off] : 0;
            }
            if (xwrn(start + b, xdfs_wst, n) != XDFS_OK)
                return XDFS_E_IO;
        }
        b += n;
    }
    /* scattered tail + indirect block */
    if (has_ind) {
        for (u32 k = 0; k < nind; k++) {
            u32 b = dsec + k;
            for (u32 q = 0; q < 512; q++) {
                u32 off = b * 512 + q;
                xdfs_sec[q] = off < len ? data[off] : 0;
            }
            if (xwr(xdfs_scat[k]) != XDFS_OK)
                return XDFS_E_IO;
        }
        for (u32 k = 0; k < XDFS_IND_MAX; k++) {
            u32 lba = k < nind ? xdfs_scat[k] : 0;
            xdfs_ind[k * 2]     = (u8)lba;
            xdfs_ind[k * 2 + 1] = (u8)(lba >> 8);
        }
        for (u32 k = 0; k < 512; k++)
            xdfs_sec[k] = xdfs_ind[k];
        if (xwr(ind_lba) != XDFS_OK)
            return XDFS_E_IO;
    }
    /* inode write — the commit point */
    if (xrd(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    u8 *p = xdfs_sec + xino_off(slot);
    xname_cpy(p, name);
    xwr32(p + SIZE_OFF, len);
    xwr32(p + START_OFF, start);
    xwr32(p + NSEC_OFF, dsec);
    xwr32(p + IND_OFF, ind_lba);
    p[USED_OFF] = 1;
    p[TYPE_OFF] = XDFS_T_FILE;
    p[PARENT_OFF] = dir < 0 ? (u8)XDFS_ROOT : (u8)dir;
    if (xwr(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    return XDFS_OK;
}

/* create a directory. Directories take no data sectors — only an
 * inode with type = DIR and a parent pointer. */
XDFS_API int xdfs_mkdir(const char *path)
{
    int dir;
    char name[13];
    int r = xsplit(path, &dir, name);
    if (r != XDFS_OK)
        return r;
    if (xino_find(name, dir, 0, 0, 0, 0, 0) >= 0)
        return XDFS_E_EXISTS;
    int slot = -1;
    for (u32 sc = 0; sc < INO_SECS && slot < 0; sc++) {
        if (xrd(INO_LBA + sc) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 i = 0; i < INO_PER_SEC; i++)
            if (!xdfs_sec[i * INO_SZ + USED_OFF]) {
                slot = (int)(sc * INO_PER_SEC + i);
                break;
            }
    }
    if (slot < 0)
        return XDFS_E_NOSLOT;
    if (xrd(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    u8 *p = xdfs_sec + xino_off(slot);
    xname_cpy(p, name);
    xwr32(p + SIZE_OFF, 0);
    xwr32(p + START_OFF, 0);
    xwr32(p + NSEC_OFF, 0);
    xwr32(p + IND_OFF, 0);
    p[USED_OFF] = 1;
    p[TYPE_OFF] = XDFS_T_DIR;
    p[PARENT_OFF] = dir < 0 ? (u8)XDFS_ROOT : (u8)dir;
    if (xwr(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    return XDFS_OK;
}

XDFS_API int xdfs_delete(const char *path)
{
    u8 type;
    int slot = xlookup(path, 0, 0, 0, 0, &type);
    if (slot < 0)
        return XDFS_E_MISSING;
    if (type == XDFS_T_DIR) {
        /* refuse to remove a directory that still has entries */
        for (u32 sc = 0; sc < INO_SECS; sc++) {
            if (xrd(INO_LBA + sc) != XDFS_OK)
                return XDFS_E_IO;
            for (u32 i = 0; i < INO_PER_SEC; i++) {
                u8 *p = xdfs_sec + i * INO_SZ;
                if (p[USED_OFF] && p[PARENT_OFF] == (u8)slot)
                    return XDFS_E_NOTEMPTY;
            }
        }
    }
    if (xrd(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    xdfs_sec[xino_off(slot) + USED_OFF] = 0;
    if (xwr(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    if (xlookup(path, 0, 0, 0, 0, 0) >= 0)
        return XDFS_E_BADDATA;      /* still visible after delete */
    return XDFS_OK;
}

/* rename and/or move an entry. The new parent must exist and be a
 * directory, the new name must be free, and moving a directory into
 * its own subtree is refused with XDFS_E_CYCLE (the parent chain of
 * the destination must never pass through the moved directory).
 * Renaming a directory needs no child fixup: children point at the
 * slot, not the name. */
XDFS_API int xdfs_rename(const char *oldpath, const char *newpath)
{
    u8 type;
    int slot = xlookup(oldpath, 0, 0, 0, 0, &type);
    if (slot < 0)
        return XDFS_E_MISSING;
    int dir;
    char name[13];
    int r = xsplit(newpath, &dir, name);
    if (r != XDFS_OK)
        return r;
    if (xino_find(name, dir, 0, 0, 0, 0, 0) >= 0)
        return XDFS_E_EXISTS;
    if (type == XDFS_T_DIR && dir >= 0) {
        int cur = dir;
        for (;;) {
            if (cur == slot)
                return XDFS_E_CYCLE;
            if (xrd(xino_sec(cur)) != XDFS_OK)
                return XDFS_E_IO;
            cur = xdfs_sec[xino_off(cur) + PARENT_OFF];
            if (cur == (u8)XDFS_ROOT || cur < 0)
                break;
        }
    }
    if (xrd(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    u8 *p = xdfs_sec + xino_off(slot);
    xname_cpy(p, name);
    p[PARENT_OFF] = dir < 0 ? (u8)XDFS_ROOT : (u8)dir;
    if (xwr(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    return XDFS_OK;
}

/* full stat: size plus direct run (start/nsec) and indirect LBA */
XDFS_API int xdfs_stat2(const char *path, u32 *size, u32 *start,
                        u32 *nsec, u32 *ind)
{
    int r = xlookup(path, size, start, nsec, ind, 0);
    return r >= 0 ? XDFS_OK : r;
}

/* size (and optionally start/nsec) of a file, XDFS_E_MISSING if absent */
XDFS_API int xdfs_stat(const char *name, u32 *size, u32 *start, u32 *nsec)
{
    return xdfs_stat2(name, size, start, nsec, 0);
}

/* logical sector b of a file: direct run first, then the indirect list */
static int xsec_lba(u32 b, u32 start, u32 nsec, u32 ind, u32 *lba)
{
    if (b < nsec) {
        *lba = start + b;
        return XDFS_OK;
    }
    if (!ind)
        return XDFS_E_BADDATA;
    if (xrd(ind) != XDFS_OK)
        return XDFS_E_IO;
    u32 k = b - nsec;
    *lba = (u32)xdfs_sec[k * 2] | ((u32)xdfs_sec[k * 2 + 1] << 8);
    return XDFS_OK;
}

/* V0.48: indirect-block read cache, scoped to one read/verify call
 * (invalidated at entry; the read paths never write, so the cache
 * stays coherent for the whole call). Saves one DREAD per scattered
 * sector — the lookup used to re-read the indirect block every time. */
static u8 xdfs_ic[512];
static u32 xdfs_ic_lba;   /* 0 = empty; indirect blocks live in the
                             data area, never at LBA 0 */

static int xind_get(u32 ind)
{
    if (xdfs_ic_lba != ind) {
        if (xdfs_sys4(SYS_DREAD, ind, (u64)xdfs_ic, 0) != 0)
            return XDFS_E_IO;
        xdfs_ic_lba = ind;
    }
    return XDFS_OK;
}

/* read-side sector lookup: like xsec_lba but takes scattered entries
 * from the indirect-block cache instead of re-reading it */
static int xsec_lba_c(u32 b, u32 start, u32 nsec, u32 ind, u32 *lba)
{
    if (b < nsec) {
        *lba = start + b;
        return XDFS_OK;
    }
    if (!ind)
        return XDFS_E_BADDATA;
    int r = xind_get(ind);
    if (r != XDFS_OK)
        return r;
    u32 k = b - nsec;
    *lba = (u32)xdfs_ic[k * 2] | ((u32)xdfs_ic[k * 2 + 1] << 8);
    return XDFS_OK;
}

/* read the whole file into buf (max bytes); returns file size.
 * V0.48: every whole-sector span — direct run or scattered — goes out
 * as one multi-sector read per run of physically consecutive LBAs
 * (capped at XDFS_RCHUNK), straight into the caller's buffer (safe —
 * those spans end at or before size). Only the partial tail sector
 * keeps the staging path: the caller's buffer may end exactly at
 * size, so a full-sector read would run past its end. */
XDFS_API int xdfs_read(const char *name, u8 *buf, u32 max)
{
    u32 size, start, nsec, ind;
    int r = xdfs_stat2(name, &size, &start, &nsec, &ind);
    if (r != XDFS_OK)
        return r;
    if (size > max)
        return XDFS_E_RANGE;
    u32 total = (size + 511) / 512;
    xdfs_ic_lba = 0;
    u32 b = 0;
    while (b < total) {
        if ((b + 1) * 512 <= size) {
            /* whole sector: coalesce the run of consecutive LBAs */
            u32 lba0;
            r = xsec_lba_c(b, start, nsec, ind, &lba0);
            if (r != XDFS_OK)
                return r;
            u32 n = 1;
            while (n < XDFS_RCHUNK && b + n < total &&
                   (b + n + 1) * 512 <= size) {
                u32 lba1;
                r = xsec_lba_c(b + n, start, nsec, ind, &lba1);
                if (r != XDFS_OK)
                    return r;
                if (lba1 != lba0 + n)
                    break;
                n++;
            }
            if (xrdn(lba0, buf + b * 512, n) != XDFS_OK)
                return XDFS_E_IO;
            b += n;
            continue;
        }
        u32 lba;
        r = xsec_lba_c(b, start, nsec, ind, &lba);
        if (r != XDFS_OK)
            return r;
        if (xrd(lba) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < 512; k++) {
            u32 off = b * 512 + k;
            if (off < size)
                buf[off] = xdfs_sec[k];
        }
        b++;
    }
    return (int)size;
}

/* byte-for-byte compare against the caller's expected content */
XDFS_API int xdfs_verify(const char *name, const u8 *data, u32 len)
{
    u32 size, start, nsec, ind;
    int r = xdfs_stat2(name, &size, &start, &nsec, &ind);
    if (r != XDFS_OK)
        return r;
    if (size != len)
        return XDFS_E_BADDATA;
    u32 total = (len + 511) / 512;
    /* the direct run may be shorter than the file when fragmentation
     * forced an early scattered tail — only bound it above */
    if (nsec > total || (total > nsec && !ind))
        return XDFS_E_BADDATA;
    xdfs_ic_lba = 0;
    u32 b = 0;
    while (b < total) {
        if ((b + 1) * 512 <= len) {
            /* whole sector: coalesced chunked read into the staging
             * buffer, then one byte-for-byte pass */
            u32 lba0;
            r = xsec_lba_c(b, start, nsec, ind, &lba0);
            if (r != XDFS_OK)
                return r;
            u32 n = 1;
            while (n < XDFS_RCHUNK && b + n < total &&
                   (b + n + 1) * 512 <= len) {
                u32 lba1;
                r = xsec_lba_c(b + n, start, nsec, ind, &lba1);
                if (r != XDFS_OK)
                    return r;
                if (lba1 != lba0 + n)
                    break;
                n++;
            }
            if (xrdn(lba0, xdfs_rst, n) != XDFS_OK)
                return XDFS_E_IO;
            for (u32 k = 0; k < n * 512; k++)
                if (data[b * 512 + k] != xdfs_rst[k])
                    return XDFS_E_BADDATA;
            b += n;
            continue;
        }
        u32 lba;
        r = xsec_lba_c(b, start, nsec, ind, &lba);
        if (r != XDFS_OK)
            return r;
        if (xrd(lba) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < 512 && b * 512 + k < len; k++)
            if (data[b * 512 + k] != xdfs_sec[k])
                return XDFS_E_BADDATA;
        b++;
    }
    return XDFS_OK;
}

/* append len bytes to the end of an existing file. Bytes that fit in
 * the tail of the last partial sector are patched in place; whole new
 * sectors extend the direct run while it stays within 64 sectors and
 * the run is actually free (never once a scattered tail exists — its
 * indices are relative to the direct run), otherwise they join the
 * scattered list, allocating the indirect block on first use. The
 * inode size update is the commit point: data and indirect blocks
 * hit the disk first, so a failed append leaves the file at its old
 * size and the patched tail bytes stay invisible. */
XDFS_API int xdfs_append(const char *path, const u8 *data, u32 len)
{
    u32 size, start, nsec, ind;
    u8 type;
    int slot = xlookup(path, &size, &start, &nsec, &ind, &type);
    if (slot < 0)
        return slot;
    if (type != XDFS_T_FILE)
        return XDFS_E_MISSING;
    if (len == 0)
        return XDFS_OK;
    if (size + len > XDFS_FILE_MAX)
        return XDFS_E_TOOBIG;

    u32 cur_total = (size + 511) / 512;
    u32 tail_off = size & 511u;
    u32 patch = 0;
    if (tail_off)
        patch = len < 512 - tail_off ? len : 512 - tail_off;
    u32 add = len - patch;
    u32 new_total = cur_total + (add + 511) / 512;

    int r = xocc_build();
    if (r != XDFS_OK)
        return r;

    /* plan the new whole sectors: extend the direct run only while
     * the file has no scattered tail and the run is free */
    u32 n_new = new_total - cur_total;
    u32 ext = 0;
    if (ind == 0 && new_total > nsec) {
        u32 want = new_total <= XDFS_MAX_SECTORS
            ? new_total - nsec : XDFS_MAX_SECTORS - nsec;
        if (want > n_new)
            want = n_new;
        if (want > 0) {
            u32 free_run = 1;
            for (u32 b = nsec; b < nsec + want; b++)
                if (occ_get(start + b)) { free_run = 0; break; }
            if (free_run) {
                ext = want;
                /* reserve the run in the bitmap at once, so the
                 * indirect block and the scattered allocations below
                 * can never land inside the extension */
                for (u32 b = nsec; b < nsec + ext; b++)
                    occ_set(start + b);
            }
        }
    }
    u32 n_scat = n_new - ext;
    if (n_scat > 0) {
        u32 have = ind ? cur_total - nsec : 0;
        if (have + n_scat > XDFS_IND_MAX)
            return XDFS_E_TOOBIG;
    }

    /* stage the indirect block: read the existing one or start clean */
    u32 ind_lba_new = 0;
    if (n_scat > 0) {
        if (ind) {
            if (xrd(ind) != XDFS_OK)
                return XDFS_E_IO;
            for (u32 k = 0; k < 512; k++)
                xdfs_ind[k] = xdfs_sec[k];
        } else {
            r = xalloc_one(&ind_lba_new);
            if (r != XDFS_OK)
                return r;
            for (u32 k = 0; k < 512; k++)
                xdfs_ind[k] = 0;
        }
    }

    /* V0.46 merged tail: when the patched tail sector is the last
     * sector of the direct run and the run is being extended, the
     * tail and the first extension sectors are physically
     * contiguous — compose them into one multi-sector write instead
     * of a lone read-modify-write round trip. */
    u32 j = 0;
    if (patch && ext && cur_total == nsec) {
        u32 tail_lba = start + cur_total - 1;
        u32 n = ext + 1;
        if (n > XDFS_WCHUNK)
            n = XDFS_WCHUNK;
        if (xrd(tail_lba) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < 512; k++)
            xdfs_wst[k] = xdfs_sec[k];
        for (u32 k = 0; k < patch; k++)
            xdfs_wst[tail_off + k] = data[k];
        for (u32 k = 512; k < n * 512; k++) {
            u32 doff = patch + (k - 512);
            xdfs_wst[k] = doff < len ? data[doff] : 0;
        }
        if (xwrn(tail_lba, xdfs_wst, n) != XDFS_OK)
            return XDFS_E_IO;
        j = n - 1;
    } else if (patch) {
        u32 lba;
        r = xsec_lba(cur_total - 1, start, nsec, ind, &lba);
        if (r != XDFS_OK)
            return r;
        if (xrd(lba) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < patch; k++)
            xdfs_sec[tail_off + k] = data[k];
        if (xwr(lba) != XDFS_OK)
            return XDFS_E_IO;
    }


    /* allocate and write the new whole sectors: extension sectors go
     * out in chunked multi-sector writes (V0.46, full chunks straight
     * from the caller's buffer), scattered sectors stay one per
     * allocation as before */
    u32 scat_base = ind ? cur_total - nsec : 0;
    while (j < n_new) {
        u32 b = cur_total + j;
        u32 lba;
        if (j < ext) {
            u32 n = ext - j;
            if (n > XDFS_WCHUNK)
                n = XDFS_WCHUNK;
            lba = start + b;
            if (patch + (j + n) * 512 <= len) {
                if (xwrn(lba, data + patch + j * 512, n) != XDFS_OK)
                    return XDFS_E_IO;
            } else {
                for (u32 q = 0; q < n * 512; q++) {
                    u32 doff = patch + j * 512 + q;
                    xdfs_wst[q] = doff < len ? data[doff] : 0;
                }
                if (xwrn(lba, xdfs_wst, n) != XDFS_OK)
                    return XDFS_E_IO;
            }
            j += n;
        } else {
            r = xalloc_one(&lba);
            if (r != XDFS_OK)
                return r;
            u32 k = scat_base + (j - ext);
            xdfs_ind[k * 2] = (u8)lba;
            xdfs_ind[k * 2 + 1] = (u8)(lba >> 8);
            for (u32 q = 0; q < 512; q++) {
                u32 doff = patch + j * 512 + q;
                xdfs_sec[q] = doff < len ? data[doff] : 0;
            }
            if (xwr(lba) != XDFS_OK)
                return XDFS_E_IO;
            j++;
        }
    }

    /* indirect block update (before the inode commit) */
    if (n_scat > 0) {
        for (u32 k = 0; k < 512; k++)
            xdfs_sec[k] = xdfs_ind[k];
        if (xwr(ind ? ind : ind_lba_new) != XDFS_OK)
            return XDFS_E_IO;
    }

    /* inode write — the commit point */
    if (xrd(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    u8 *p = xdfs_sec + xino_off(slot);
    xwr32(p + SIZE_OFF, size + len);
    if (ext)
        xwr32(p + NSEC_OFF, nsec + ext);
    if (n_scat > 0 && ind == 0)
        xwr32(p + IND_OFF, ind_lba_new);
    if (xwr(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    return XDFS_OK;
}

/* overwrite bytes at an arbitrary offset inside an existing file.
 * The file never grows here — regions past the current size are
 * refused with XDFS_E_RANGE (growth is xdfs_append's job). Writes go
 * sector by sector: a whole sector is composed in the buffer and
 * written directly, a partial sector is read, patched and written
 * back. Each sector is its own commit; a failed multi-sector write
 * may leave earlier sectors updated (like real filesystems, no
 * multi-sector transaction).
 * V0.46: whole-sector spans inside the direct run go out as chunked
 * multi-sector writes (one FLUSH per chunk); partial head/tail
 * sectors and scattered sectors keep the per-sector paths. */
XDFS_API int xdfs_write(const char *path, u32 off, const u8 *data, u32 len)
{
    u32 size, start, nsec, ind;
    u8 type;
    int slot = xlookup(path, &size, &start, &nsec, &ind, &type);
    if (slot < 0)
        return slot;
    if (type != XDFS_T_FILE)
        return XDFS_E_MISSING;
    if (len == 0)
        return XDFS_OK;
    if (off >= size || size - off < len)
        return XDFS_E_RANGE;

    u32 b = off >> 9, o = off & 511u;
    /* leading partial sector: read-modify-write (unchanged) */
    if (o != 0 && len > 0) {
        u32 lba;
        int r = xsec_lba(b, start, nsec, ind, &lba);
        if (r != XDFS_OK)
            return r;
        u32 c = 512 - o;
        if (c > len)
            c = len;
        if (xrd(lba) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < c; k++)
            xdfs_sec[o + k] = data[k];
        if (xwr(lba) != XDFS_OK)
            return XDFS_E_IO;
        data += c;
        len -= c;
        b++;
    }
    /* whole-sector span: chunked multi-sector writes while the mapping
     * stays inside the contiguous direct run (V0.46); scattered
     * sectors fall back to one-per-sector writes */
    u32 whole = len / 512;
    while (whole > 0) {
        u32 n = whole;
        if (n > XDFS_WCHUNK)
            n = XDFS_WCHUNK;
        if (b + n > nsec)
            n = nsec > b ? nsec - b : 0;
        u32 lba;
        int r = xsec_lba(b, start, nsec, ind, &lba);
        if (r != XDFS_OK)
            return r;
        if (n == 0) {
            for (u32 k = 0; k < 512; k++)
                xdfs_sec[k] = data[k];
            if (xwr(lba) != XDFS_OK)
                return XDFS_E_IO;
            n = 1;
        } else {
            if (xwrn(lba, data, n) != XDFS_OK)
                return XDFS_E_IO;
        }
        data += n * 512;
        len -= n * 512;
        b += n;
        whole = len / 512;
    }
    /* trailing partial sector: read-modify-write (unchanged) */
    if (len > 0) {
        u32 lba;
        int r = xsec_lba(b, start, nsec, ind, &lba);
        if (r != XDFS_OK)
            return r;
        if (xrd(lba) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 k = 0; k < len; k++)
            xdfs_sec[k] = data[k];
        if (xwr(lba) != XDFS_OK)
            return XDFS_E_IO;
    }
    return XDFS_OK;
}

/* shrink or grow an existing file to new_size bytes. Shrinking frees
 * the sectors past the new EOF: if the file fits in the direct run
 * again the whole scattered list and the indirect block are released
 * (the inode drops the ind pointer, the sectors turn free at once —
 * occupancy is derived from the inode table), otherwise only the
 * scattered entries past the new EOF are cleared. Growing fills the
 * new region with zeros in append-sized chunks, reusing the append
 * commit logic. The inode write-back is the commit point. */
XDFS_API int xdfs_truncate(const char *path, u32 new_size)
{
    u32 size, start, nsec, ind;
    u8 type;
    int slot = xlookup(path, &size, &start, &nsec, &ind, &type);
    if (slot < 0)
        return slot;
    if (type != XDFS_T_FILE)
        return XDFS_E_MISSING;
    if (new_size == size)
        return XDFS_OK;
    if (new_size > XDFS_FILE_MAX)
        return XDFS_E_TOOBIG;

    if (new_size > size) {
        /* grow: append zero chunks (each append commits on its own) */
        static u8 xzero[4096];
        u32 remain = new_size - size;
        while (remain > 0) {
            u32 chunk = remain < 4096 ? remain : 4096;
            int r = xdfs_append(path, xzero, chunk);
            if (r != XDFS_OK)
                return r;
            remain -= chunk;
        }
        return XDFS_OK;
    }

    /* shrink */
    u32 new_total = (new_size + 511) / 512;
    if (new_total > nsec) {
        /* keep the first (new_total - nsec) scattered entries; the
         * indirect block goes through its own buffer so the shared
         * sector buffer stays free for the inode write-back below */
        u32 keep = new_total - nsec;
        if (xdfs_sys4(SYS_DREAD, ind, (u64)xdfs_ind, 0) != 0)
            return XDFS_E_IO;
        for (u32 k = keep * 2; k < 512; k++)
            xdfs_ind[k] = 0;
        if (xdfs_sys4(SYS_DWRITE, ind, (u64)xdfs_ind, 0) != 0)
            return XDFS_E_IO;
    }
    if (xrd(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    u8 *p = xdfs_sec + xino_off(slot);
    xwr32(p + SIZE_OFF, new_size);
    if (new_total <= nsec) {
        /* back inside the direct run: drop the scattered list and
         * the indirect block, trim the run */
        xwr32(p + NSEC_OFF, new_total);
        if (ind)
            xwr32(p + IND_OFF, 0);
    }
    if (xwr(xino_sec(slot)) != XDFS_OK)
        return XDFS_E_IO;
    return XDFS_OK;
}

/* create if absent, verify if present — reboot-aware convenience */
XDFS_API int xdfs_ensure(const char *path, const u8 *data, u32 len)
{
    int r = xlookup(path, 0, 0, 0, 0, 0);
    if (r >= 0)
        return xdfs_verify(path, data, len);
    if (r == XDFS_E_MISSING)
        return xdfs_create(path, data, len);
    return r;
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

/* list one directory's children: parent = XDFS_ROOT for the root,
 * else the directory's slot. Directory names get a trailing '/'. */
static int xlist_dir(u8 parent)
{
    put_str("[xdfs] directory:");
    for (u32 sc = 0; sc < INO_SECS; sc++) {
        if (xrd(INO_LBA + sc) != XDFS_OK)
            return XDFS_E_IO;
        for (u32 i = 0; i < INO_PER_SEC; i++) {
            u8 *p = xdfs_sec + i * INO_SZ;
            if (!p[USED_OFF] || p[PARENT_OFF] != parent)
                continue;
            put_str(" ");
            put_str((const char *)(p + NAME_OFF));
            if (p[TYPE_OFF] == XDFS_T_DIR)
                put_str("/");
            put_str("(");
            put_num(xrd32(p + SIZE_OFF));
            put_str("B)");
        }
    }
    put_str("\n");
    return XDFS_OK;
}

/* list the root directory */
XDFS_API int xdfs_list(void)
{
    return xlist_dir((u8)XDFS_ROOT);
}

/* list the directory at path; XDFS_E_MISSING if it is absent or a file */
XDFS_API int xdfs_list_at(const char *path)
{
    u8 type;
    int d = xlookup(path, 0, 0, 0, 0, &type);
    if (d < 0)
        return d;
    if (type != XDFS_T_DIR)
        return XDFS_E_MISSING;
    return xlist_dir((u8)d);
}

#endif /* XDFS_H */
