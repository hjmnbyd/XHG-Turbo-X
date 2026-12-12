/* XHG Turbo X V0.11 — ramfs demo (lingguang rewrite).
 * Saves a file, loads it back and verifies byte-for-byte, lists the
 * ramfs, adds a second file and lists again, then deletes it (FDEL,
 * V0.11) and verifies it is gone. Runs as a plain ring-3 program (no
 * scheduler needed). Exit 42 on success, 3 on mismatch.
 */
typedef unsigned long u64;
typedef unsigned int u32;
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

#define SYS_EXIT  1
#define SYS_WRITE 2
#define SYS_FSAVE 16
#define SYS_FLOAD 17
#define SYS_FLS   18
#define SYS_FDEL  24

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

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;
    const char *msg = "hello from xhg ramfs";
    u64 len = 0;
    while (msg[len]) len++;

    if (sys4(SYS_FSAVE, (u64)"greeting.txt", (u64)msg, len) != 0) {
        put_str("[fsdemo] save failed\n");
        sys4(SYS_EXIT, 1, 0, 0);
        return;
    }

    char buf[64];
    i64 n = sys4(SYS_FLOAD, (u64)"greeting.txt", (u64)buf, 64);
    if (n != (i64)len) {
        put_str("[fsdemo] load returned ");
        put_num((u64)n);
        put_str(", expected ");
        put_num(len);
        put_str("\n");
        sys4(SYS_EXIT, 2, 0, 0);
        return;
    }
    for (u64 i = 0; i < len; i++) {
        if (buf[i] != msg[i]) {
            put_str("[fsdemo] content mismatch\n");
            sys4(SYS_EXIT, 3, 0, 0);
            return;
        }
    }
    put_str("[fsdemo] saved and verified ");
    put_num(len);
    put_str(" bytes: ");
    sys4(SYS_WRITE, (u64)buf, (u64)n, 0);
    put_str("\n");

    put_str("[fsdemo] ramfs listing:\n");
    sys4(SYS_FLS, 0, 0, 0);

    sys4(SYS_FSAVE, (u64)"notes.txt", (u64)"second file", 11);
    put_str("[fsdemo] after the second save:\n");
    sys4(SYS_FLS, 0, 0, 0);

    /* V0.11: delete notes.txt and verify it is gone */
    if (sys4(SYS_FDEL, (u64)"notes.txt", 0, 0) != 0) {
        put_str("[fsdemo] delete failed\n");
        sys4(SYS_EXIT, 4, 0, 0);
        return;
    }
    put_str("[fsdemo] deleted notes.txt, listing:\n");
    sys4(SYS_FLS, 0, 0, 0);
    if (sys4(SYS_FLOAD, (u64)"notes.txt", (u64)buf, 64) != -1) {
        put_str("[fsdemo] deleted file still readable!\n");
        sys4(SYS_EXIT, 5, 0, 0);
        return;
    }
    put_str("[fsdemo] deleted file reads -1 (gone)\n");

    put_str("[fsdemo] done\n");
    sys4(SYS_EXIT, 42, 0, 0);
}
