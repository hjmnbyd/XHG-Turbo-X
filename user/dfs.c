/* XHG Turbo X V0.29 — mini disk filesystem demo (lingguang rewrite).
 * A tiny user-space filesystem built directly on the V0.27 block
 * device syscalls (DREAD=34 / DWRITE=35): no kernel changes, only
 * disk sectors. Layout on the boot disk:
 *   LBA 512  superblock: magic "XDFS" + u32 version + u32 count
 *   LBA 513  inode sector: 16 slots x 32 bytes
 *            {name[12]; u32 size; u32 start; u32 blocks; u32 used}
 *   LBA 640+ data area: slot i owns the 4 consecutive sectors
 *            starting at DATA0 + i*4 (2 KB per file, fixed)
 * The demo is reboot-aware: on a fresh disk it formats, creates two
 * files and verifies them; on the next boot the same demo finds the
 * filesystem intact and verifies the old files byte-for-byte —
 * persistence across a full reboot, which ramfs cannot do.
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
#define MAX_FILES   16
#define FILE_BLOCKS 4
#define FILE_MAX    (FILE_BLOCKS * 512)

#define INO_SZ    32
#define NAME_OFF  0
#define SIZE_OFF  12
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

/* returns slot index, or -1 if absent */
static int ino_find(const char *name)
{
    sread(INO_LBA);
    for (u32 i = 0; i < MAX_FILES; i++) {
        u8 *p = sec + i * INO_SZ;
        if (p[USED_OFF] && name_eq(p, name))
            return (int)i;
    }
    return -1;
}

static void ino_put(u32 slot, const char *name, u32 size)
{
    sread(INO_LBA);
    u8 *p = sec + slot * INO_SZ;
    name_cpy(p, name);
    p[SIZE_OFF + 0] = (u8)size;
    p[SIZE_OFF + 1] = (u8)(size >> 8);
    p[SIZE_OFF + 2] = (u8)(size >> 16);
    p[SIZE_OFF + 3] = (u8)(size >> 24);
    p[USED_OFF] = 1;
    swrite(INO_LBA);
}

static u32 ino_size(const char *name)
{
    sread(INO_LBA);
    for (u32 i = 0; i < MAX_FILES; i++) {
        u8 *p = sec + i * INO_SZ;
        if (p[USED_OFF] && name_eq(p, name)) {
            u32 s = p[SIZE_OFF] | (p[SIZE_OFF+1] << 8) |
                    (p[SIZE_OFF+2] << 16) | ((u32)p[SIZE_OFF+3] << 24);
            return s;
        }
    }
    fail(3);
    return 0;
}

static void dfs_format(void)
{
    for (u32 k = 0; k < 512; k++)
        sec[k] = 0;
    swrite(INO_LBA);
    sec[0] = 'X'; sec[1] = 'D'; sec[2] = 'F'; sec[3] = 'S';
    sec[4] = 1;                      /* version */
    swrite(SB_LBA);
}

static void dfs_create(const char *name, u32 len)
{
    if (len > FILE_MAX)
        fail(4);
    int slot = -1;
    sread(INO_LBA);
    for (u32 i = 0; i < MAX_FILES; i++)
        if (!sec[i * INO_SZ + USED_OFF]) {
            slot = (int)i;
            break;
        }
    if (slot < 0)
        fail(5);
    u32 start = DATA0 + (u32)slot * FILE_BLOCKS;
    for (u32 b = 0; b < FILE_BLOCKS; b++) {
        for (u32 k = 0; k < 512; k++) {
            u32 off = b * 512 + k;
            sec[k] = off < len ? fbuf[off] : 0;
        }
        swrite(start + b);
    }
    ino_put((u32)slot, name, len);
}

static void dfs_verify(const char *name, u32 len)
{
    u32 size = ino_size(name);
    if (size != len)
        fail(6);
    int slot = ino_find(name);
    if (slot < 0)
        fail(7);
    u32 start = DATA0 + (u32)slot * FILE_BLOCKS;
    for (u32 b = 0; b < (len + 511) / 512; b++) {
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
        u32 s = p[SIZE_OFF] | (p[SIZE_OFF+1] << 8) |
                (p[SIZE_OFF+2] << 16) | ((u32)p[SIZE_OFF+3] << 24);
        put_num(s);
        put_str("B)");
    }
    put_str("\n");
}

static void create_and_check(const char *name, u32 len)
{
    if (ino_find(name) >= 0)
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
    if (ino_find(name) < 0)
        fail(10);                   /* file lost across reboot */
    fill_pattern(name, len);
    dfs_verify(name, len);
    put_str("[dfs] ");
    put_str(name);
    put_str(" survived reboot, ");
    put_num(len);
    put_str(" bytes verified\n");
}

/* V0.29: free the inode slot; data sectors are simply abandoned */
static void dfs_delete(const char *name)
{
    int slot = ino_find(name);
    if (slot < 0)
        fail(11);                   /* deleting a missing file */
    sread(INO_LBA);
    sec[slot * INO_SZ + USED_OFF] = 0;
    swrite(INO_LBA);
    if (ino_find(name) >= 0)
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
    if (ino_find(name) >= 0)
        fail(13);                   /* deletion did not persist */
    put_str("[dfs] ");
    put_str(name);
    put_str(" absent after reboot (delete persisted)\n");
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    sread(SB_LBA);
    int fresh = !(sec[0] == 'X' && sec[1] == 'D' && sec[2] == 'F' && sec[3] == 'S');
    if (fresh) {
        dfs_format();
        put_str("[dfs] fresh disk, formatted (XDFS v1)\n");
        create_and_check("hello.txt", 1536);
        /* delete then recreate: the freed slot must be reusable */
        create_and_check("world.bin", 1000);
        dfs_delete("world.bin");
        put_str("[dfs] world.bin deleted\n");
        create_and_check("world.bin", 1000);
        put_str("[dfs] world.bin recreated in freed slot\n");
        /* create + delete a scratch file: the delete must persist */
        create_delete_check("tmp.dat", 512);
    } else {
        put_str("[dfs] found existing XDFS filesystem\n");
        load_and_check("hello.txt", 1536);
        load_and_check("world.bin", 1000);
        absent_check("tmp.dat");
    }
    dfs_list();

    put_str("[dfs] ok: disk filesystem verified\n");
    sys4(SYS_EXIT, 7, 0, 0);
}
