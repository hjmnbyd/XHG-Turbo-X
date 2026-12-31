/* XHG Turbo X V0.49 — NIC probe demo (lingguang rewrite).
 * Asks the kernel for the e1000 probe results (NETINFO=41) and
 * prints the MAC address plus the MMIO BAR. Exit 7 when a NIC is
 * present, 8 when the probe came up empty.
 */
typedef unsigned long u64;
typedef unsigned int u32;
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

#define SYS_EXIT   1
#define SYS_WRITE  2
#define SYS_NETINFO 41

static void put_str(const char *s)
{
    u64 n = 0;
    while (s[n]) n++;
    sys3(SYS_WRITE, (u64)s, n);
}

static void put_hexbyte(u32 b)
{
    static const char h[] = "0123456789abcdef";
    char s[3];
    s[0] = h[(b >> 4) & 15];
    s[1] = h[b & 15];
    s[2] = 0;
    put_str(s);
}

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    u64 info[2];
    i64 ret = sys3(SYS_NETINFO, (u64)info, 0);
    if (ret != 0) {
        put_str("[nic] no NIC probed (ret=");
        u32 r = (u32)(-ret);
        put_hexbyte(r >> 8);
        put_hexbyte(r & 0xFF);
        put_str(")\n");
        sys3(SYS_EXIT, 8, 0);
    }

    u64 v = info[0];
    put_str("[nic] MAC ");
    for (int i = 0; i < 6; i++) {
        if (i) put_str(":");
        put_hexbyte((u32)((v >> (8 * i)) & 0xFF));
    }
    put_str("\n");

    put_str("[nic] MMIO BAR 0x");
    u32 bar = (u32)info[1];
    for (int i = 3; i >= 0; i--)
        put_hexbyte((bar >> (i * 8)) & 0xFF);
    put_str("\n");

    put_str("[nic] ok: e1000 probe verified\n");
    sys3(SYS_EXIT, 7, 0);
}
