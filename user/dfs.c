/* XHG Turbo X V0.30 — mini disk filesystem demo (lingguang rewrite).
 * XDFS v2: variable-length contiguous allocation. Layout:
 *   LBA 512  superblock: magic "XDFS" + u32 version (2)
 *   LBA 513  inode sector: 16 slots x 32 bytes
 *            {name[12]; u32 size; u32 start; u32 nsec; u8 used}
 *   [640,2880) data area: a file owns ceil(size/512) consecutive
 *   sectors, allocated first-fit from the occupancy implied by the
 *   inode table itself — no extra metadata on disk. Delete clears
 *   the used bit and the space is reusable at once; both the delete
 *   and the placement persist across a full reboot. Max file is
 *   64 sectors = 32 KB (v1 capped every file at 4 sectors = 2 KB).
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef long i64;

static i64 sys4(u64 nr, u64 a1, u64 a2, u64 a3)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                 : "memory");
    return ret;
}

#define SYS_EXIT   1
#define SYS_WRITE  2
#define SYS_DREAD  34
#define SYS_DWRITE 35

static void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys4(SYS_WRITE, (u64)s, n, 0);
}

static void put_num(u64 v)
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

static void fail(u64 code)
{
    put_str("[dfs] FAILED code=");
    put_num(code);
    put_str("\n");
    sys4(SYS_EXIT, code, 0, 0);
}

#define SB_LBA      512
#define INO_LBA     513
#define DATA0       640
#define DATA_END    2880
#define MAX_FILES   16
#define MAX_SECTORS 64
#define FILE_MAX    (MAX_SECTORS * 512)

#define INO_SZ    32
#define NAME_OFF  0
#define SIZE_OFF  12
#define START_OFF 16
#define NSEC_OFF  20
#define USED_OFF  24

static u8 sec[512];
static u8 fbuf[FILE_MAX];

static void sread(u32 lba)
{
    if (sys4(SYS_DREAD, lba, (u64)sec, 0) != 0)
        fail(1);
}

static void swrite(u32 lba)
{
    if (sys4(SYS_DWRITE, lba, (u64)sec, 0) != 0)
        fail(2);
}

/* deterministic pattern: pure function of the name, so both boots
 * expect identical bytes without sharing memory */
static void fill_pattern(const char *name, u32 len)
{
    u32 h = 0;
    for (u32 i = 0; name[i]; i++)
        h = h * 131 + name[i];
    for (u32 k = 0; k < len; k++)
        fbuf[k] = (u8)(k * 13 + h);
}

static int name_eq(const u8 *slot, const char *name)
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

static void name_cpy(u8 *slot, const char *name)
{
    for (u32 i = 0; i < 12; i++)
        slot[NAME_OFF + i] = (u8)(name[i] ? name[i] : 0);
}

static u32 rd32(const u8 *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((u32)p[3] << 24);
}

static void wr32(u8 *p, u32 v)
{
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
}

/* fetch one inode by name; returns slot index or -1 if absent */
static int ino_get(const char *name, u32 *size, u32 *start, u32 *nsec)
{
    sread(INO_LBA);
    for (u32 i = 0; i < MAX_FILES; i++) {
        u8 *p = sec + i * INO_SZ;
        if (p[USED_OFF] && name_eq(p, name)) {
            if (size)  *size  = rd32(p + SIZE_OFF);
            if (start) *start = rd32(p + START_OFF);
            if (nsec)  *nsec  = rd32(p + NSEC_OFF);
            return (int)i;
        }
    }
    return -1;
}

static void ino_put(u32 slot, const char *name, u32 size, u32 start, u32 nsec)
{
    sread(INO_LBA);
    u8 *p = sec + slot * INO_SZ;
    name_cpy(p, name);
    wr32(p + SIZE_OFF, size);
    wr32(p + START_OFF, start);
    wr32(p + NSEC_OFF, nsec);
    p[USED_OFF] = 1;
    swrite(INO_LBA);
}

static void dfs_format(void)
{
    for (u32 k = 0; k < 512; k++)
        sec[k] = 0;
    swrite(INO_LBA);
    sec[0] = 'X'; sec[1] = 'D'; sec[2] = 'F'; sec[3] = 'S';
    wr32(sec + 4, 2);                /* version 2 */
    swrite(SB_LBA);
}

/* first-fit contiguous run of nsec free sectors, derived purely from
 * the inode table: walk from DATA0, jump past any overlapping file */
static int find_run(u32 nsec, u32 *out)
{
    u32 lba = DATA0;
    while (lba + nsec <= DATA_END) {
        u32 next = lba + nsec;
        int clash = 0;
        sread(INO_LBA);
        for (u32 i = 0; i < MAX_FILES; i++) {
            u8 *p = sec + i * INO_SZ;
            if (!p[USED_OFF])
                continue;
            u32 s = rd32(p + START_OFF);
            u32 n = rd32(p + NSEC_OFF);
            if (lba < s + n && s < lba + nsec) {
                clash = 1;
                if (s + n > next)
                    next = s + n;
            }
        }
        if (!clash) {
            *out = lba;
            return 0;
        }
        lba = next;
    }
    return -1;
}

static void dfs_create(const char *name, u32 len)
{
    if (len > FILE_MAX)
        fail(15);                   /* over the 32 KB cap */
    u32 nsec = (len + 511) / 512;
    u32 start;
    if (find_run(nsec, &start) < 0)
        fail(14);                   /* no contiguous space */
    int slot = -1;
    sread(INO_LBA);
    for (u32 i = 0; i < MAX_FILES; i++)
        if (!sec[i * INO_SZ + USED_OFF]) {
            slot = (int)i;
            break;
        }
    if (slot < 0)
        fail(5);
    for (u32 b = 0; b < nsec; b++) {
        for (u32 k = 0; k < 512; k++) {
            u32 off = b * 512 + k;
            sec[k] = off < len ? fbuf[off] : 0;
        }
        swrite(start + b);
    }
    ino_put((u32)slot, name, len, start, nsec);
}

static void dfs_verify(const char *name, u32 len)
{
    u32 size, start, nsec;
    if (ino_get(name, &size, &start, &nsec) < 0)
        fail(7);
    if (size != len || nsec != (len + 511) / 512)
        fail(6);
    for (u32 b = 0; b < nsec; b++) {
        sread(start + b);
        for (u32 k = 0; k < 512 && b * 512 + k < len; k++)
            if (fbuf[b * 512 + k] != sec[k])
                fail(8);
    }
}

static void dfs_list(void)
{
    sread(INO_LBA);
    put_str("[dfs] directory:");
    for (u32 i = 0; i < MAX_FILES; i++) {
        u8 *p = sec + i * INO_SZ;
        if (!p[USED_OFF])
            continue;
        put_str(" ");
        put_str((const char *)(p + NAME_OFF));
        put_str("(");
        put_num(rd32(p + SIZE_OFF));
        put_str("B)");
    }
    put_str("\n");
}

static void create_and_check(const char *name, u32 len)
{
    if (ino_get(name, 0, 0, 0) >= 0)
        fail(9);                    /* fresh boot must not see old files */
    fill_pattern(name, len);
    dfs_create(name, len);
    dfs_verify(name, len);
    put_str("[dfs] ");
    put_str(name);
    put_str(" created, ");
    put_num(len);
    put_str(" bytes verified\n");
}

static void load_and_check(const char *name, u32 len)
{
    if (ino_get(name, 0, 0, 0) < 0)
        fail(10);                   /* file lost across reboot */
    fill_pattern(name, len);
    dfs_verify(name, len);
    put_str("[dfs] ");
    put_str(name);
    put_str(" survived reboot, ");
    put_num(len);
    put_str(" bytes verified\n");
}

/* free the inode slot; with v2 the space is free at once, since the
 * occupancy is derived from the inode table itself */
static void dfs_delete(const char *name)
{
    int slot = ino_get(name, 0, 0, 0);
    if (slot < 0)
        fail(11);                   /* deleting a missing file */
    sread(INO_LBA);
    sec[slot * INO_SZ + USED_OFF] = 0;
    swrite(INO_LBA);
    if (ino_get(name, 0, 0, 0) >= 0)
        fail(12);                   /* still visible after delete */
}

static void create_delete_check(const char *name, u32 len)
{
    create_and_check(name, len);
    dfs_delete(name);
    put_str("[dfs] ");
    put_str(name);
    put_str(" deleted\n");
}

static void absent_check(const char *name)
{
    if (ino_get(name, 0, 0, 0) >= 0)
        fail(13);                   /* deletion did not persist */
    put_str("[dfs] ");
    put_str(name);
    put_str(" absent after reboot (delete persisted)\n");
}

/* the freed gap must be reused at the exact first-fit position */
static void expect_start(const char *name, u32 lba)
{
    u32 start;
    if (ino_get(name, 0, &start, 0) < 0)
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

    sread(SB_LBA);
    int fresh = !(sec[0] == 'X' && sec[1] == 'D' && sec[2] == 'F' && sec[3] == 'S'
                  && rd32(sec + 4) == 2);
    if (fresh) {
        dfs_format();
        put_str("[dfs] fresh disk, formatted (XDFS v2)\n");
        create_and_check("hello.txt", 1536);   /* 3 sectors  [640,643) */
        create_and_check("world.bin", 1000);   /* 2 sectors  [643,645) */
        create_and_check("big.bin", 10000);    /* 20 sectors [645,665) */
        dfs_delete("world.bin");
        put_str("[dfs] world.bin deleted\n");
        create_and_check("small.bin", 512);    /* must land at 643 */
        expect_start("small.bin", 643);
        create_delete_check("tmp.dat", 512);   /* lands at 644, then freed */
    } else {
        put_str("[dfs] found existing XDFS filesystem\n");
        load_and_check("hello.txt", 1536);
        load_and_check("small.bin", 512);
        load_and_check("big.bin", 10000);
        absent_check("tmp.dat");
    }
    dfs_list();

    put_str("[dfs] ok: disk filesystem verified\n");
    sys4(SYS_EXIT, 7, 0, 0);
}
