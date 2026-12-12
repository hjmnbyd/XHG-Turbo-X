/* XHG Turbo X V0.8 — demand-paging demo (lingguang rewrite).
 * Writes to 0x03800000, inside the user grow window but not mapped
 * for ring 3 yet. The first store #PFs; the kernel sees CR2 inside
 * the window, flips the covering 2MiB PDE to user and returns — the
 * same instruction retries and succeeds. Reads the value back.
 */
typedef unsigned long u64;

static u64 sys2(u64 nr, u64 a1, u64 a2)
{
    u64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2)
                 : "memory");
    return ret;
}

#define SYS_EXIT  1
#define SYS_WRITE 2

static void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys2(SYS_WRITE, (u64)s, n);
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
    volatile u64 *p = (volatile u64 *)0x03800000ull;

    put_str("grow: touching 0x03800000 (not mapped for ring 3 yet)...\n");
    *p = 0x58584758ull;              /* first store faults, kernel maps it */
    u64 v = *p;
    put_str("grow: fault handled on demand, read back 0x");
    put_hex(v);
    put_str("\n");
    sys2(SYS_EXIT, 9, 0);
    for (;;)
        asm volatile("hlt");
}
