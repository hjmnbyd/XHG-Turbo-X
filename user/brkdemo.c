/* XHG Turbo X V0.9 — user heap (brk) demo (lingguang rewrite).
 * Queries the break, grows it, then writes and reads back a pattern
 * through the freshly materialized pages (demand paging maps them on
 * the first touch). Exit 42 on success, 1 on mismatch.
 */
typedef unsigned long u64;
typedef long i64;

static i64 sys3(u64 nr, u64 a1, u64 a2)
{
    i64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2)
                 : "memory");
    return ret;
}

#define SYS_EXIT  1
#define SYS_WRITE 2
#define SYS_BRK   12

static void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys3(SYS_WRITE, (u64)s, n);
}

static void put_hex(u64 v)
{
    static const char digits[] = "0123456789abcdef";
    char buf[17];
    int i = 16;
    buf[i] = 0;
    for (int k = 0; k < 16; k++) {
        buf[--i] = digits[v & 0xF];
        v >>= 4;
    }
    put_str(&buf[i]);
}

void _start(void) __attribute__((section(".text.start")));
void _start(void)
{
    u64 base = (u64)sys3(SYS_BRK, 0, 0);
    put_str("brk: heap base 0x");
    put_hex(base);
    put_str("\n");

    u64 nb = (u64)sys3(SYS_BRK, base + 0x4000, 0);
    put_str("brk: grown to 0x");
    put_hex(nb);
    put_str("\n");

    volatile u64 *p = (volatile u64 *)base;
    p[0] = 0x1122334455667788ull;
    p[1] = 0xa5a5a5a5a5a5a5a5ull;
    u64 a = p[0], b = p[1];

    put_str("brk: read back 0x");
    put_hex(a);
    put_str(" 0x");
    put_hex(b);
    put_str("\n");

    if (a == 0x1122334455667788ull && b == 0xa5a5a5a5a5a5a5a5ull) {
        put_str("brk: heap works\n");
        sys3(SYS_EXIT, 42, 0);
    } else {
        put_str("brk: MISMATCH\n");
        sys3(SYS_EXIT, 1, 0);
    }
}
