/* XHG Turbo X V0.26 — ramfs directory demo (lingguang rewrite).
 * Builds a small tree with FMKDIR (32), stores files under paths,
 * reads them back, lists directories with FLSBUF (33), and checks
 * the failure cases: saving into a missing directory, duplicate
 * mkdir, deleting a non-empty directory. The old flat layout keeps
 * working — root children. Exit 7 on success, 9 on any mismatch.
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
#define SYS_FSAVE  16
#define SYS_FLOAD  17
#define SYS_FDEL   24
#define SYS_FMKDIR 32
#define SYS_FLSBUF 33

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

struct dirent_rec {
    char name[12];
    u64  len;
    u64  is_dir;
};

static struct dirent_rec entries[16];

static int find_in_list(const char *name, int is_dir, i64 count)
{
    for (i64 i = 0; i < count; i++) {
        const char *a = entries[i].name;
        const char *b = name;
        int same = 1;
        for (int c = 0; c < 12; c++) {
            if (a[c] != b[c]) { same = 0; break; }
            if (a[c] == 0) break;
        }
        if (same && (i64)entries[i].is_dir == is_dir)
            return 1;
    }
    return 0;
}

static void fail(u64 code)
{
    put_str("[fsdir] FAILED\n");
    sys4(SYS_EXIT, code, 0, 0);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    const char *msg = "nested dir write";
    u64 len = 0;
    while (msg[len]) len++;

    /* build the tree */
    if (sys4(SYS_FMKDIR, (u64)"docs", 0, 0) != 0) fail(1);
    if (sys4(SYS_FMKDIR, (u64)"docs/sub", 0, 0) != 0) fail(1);
    if (sys4(SYS_FSAVE, (u64)"docs/readme.txt", (u64)msg, len) != 0) fail(1);
    if (sys4(SYS_FSAVE, (u64)"docs/sub/nested", (u64)msg, len) != 0) fail(1);
    put_str("[fsdir] tree built: docs/{readme.txt, sub/nested}\n");

    /* read back through the path */
    u8 buf[32];
    i64 n = sys4(SYS_FLOAD, (u64)"docs/readme.txt", (u64)buf, sizeof(buf));
    if (n != (i64)len) fail(2);
    for (u64 k = 0; k < len; k++)
        if (buf[k] != (u8)msg[k]) fail(2);
    put_str("[fsdir] path load verified byte-for-byte\n");

    /* failure cases */
    if (sys4(SYS_FSAVE, (u64)"missing/file", (u64)msg, len) == 0) fail(3);
    if (sys4(SYS_FMKDIR, (u64)"docs", 0, 0) == 0) fail(3);
    put_str("[fsdir] missing-dir save and duplicate mkdir rejected\n");

    /* list root: exactly one entry, the docs directory */
    i64 cnt = sys4(SYS_FLSBUF, 0, (u64)entries, sizeof(entries));
    if (cnt != 1 || !find_in_list("docs", 1, cnt)) fail(4);

    /* list docs: readme.txt (file) + sub (dir) */
    cnt = sys4(SYS_FLSBUF, (u64)"docs", (u64)entries, sizeof(entries));
    if (cnt != 2) fail(4);
    if (!find_in_list("readme.txt", 0, cnt)) fail(4);
    if (!find_in_list("sub", 1, cnt)) fail(4);
    put_str("[fsdir] root and docs listings correct\n");

    /* directory removal rules */
    if (sys4(SYS_FDEL, (u64)"docs/sub", 0, 0) == 0) fail(5);   /* not empty */
    if (sys4(SYS_FDEL, (u64)"docs/sub/nested", 0, 0) != 0) fail(5);
    if (sys4(SYS_FDEL, (u64)"docs/sub", 0, 0) != 0) fail(5);
    cnt = sys4(SYS_FLSBUF, (u64)"docs", (u64)entries, sizeof(entries));
    if (cnt != 1 || !find_in_list("readme.txt", 0, cnt)) fail(5);
    put_str("[fsdir] empty-only directory removal verified\n");

    put_str("[fsdir] ok: directories verified\n");
    sys4(SYS_EXIT, 7, 0, 0);
}
