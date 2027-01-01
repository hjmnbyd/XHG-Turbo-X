/* XHG Turbo X V0.50 — NIC TX demo (lingguang rewrite).
 * Asks the kernel for the e1000 probe results (NETINFO=41), prints
 * the MAC address plus the MMIO BAR, then pushes three real Ethernet
 * frames out the kernel TX ring via NETSEND=42: broadcast dst, our
 * MAC as src, payload carrying the magic "XHGTX050" so an outside
 * packet dump can verify the bytes on the wire.
 * Exit 7 when a NIC is present and all frames went out, 8 otherwise.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;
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
#define SYS_NETSEND 42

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

    /* V0.50: three real frames through the kernel TX ring. Broadcast
     * destination, our MAC as source, payload carries "XHGTX050" +
     * frame number so a host-side packet dump can verify the bytes. */
    static u8 frame[300];
    u8 mac[6];
    for (int i = 0; i < 6; i++)
        mac[i] = (u8)((v >> (8 * i)) & 0xFF);
    for (int i = 0; i < 6; i++) frame[i] = 0xFF;          /* dst: broadcast */
    for (int i = 0; i < 6; i++) frame[6 + i] = mac[i];    /* src: us */
    frame[12] = 0x08; frame[13] = 0x00;                   /* ethertype slot */
    static const char magic[] = "XHGTX050";
    for (int i = 0; i < 8; i++) frame[14 + i] = (u8)magic[i];

    static const u32 lens[3] = { 60, 100, 300 };
    for (int f = 0; f < 3; f++) {
        u32 len = lens[f];
        frame[22] = (u8)('0' + f);                        /* frame number */
        for (u32 b = 23; b < len; b++)
            frame[b] = (u8)('A' + (b & 15));
        i64 r = sys3(SYS_NETSEND, (u64)frame, len);
        if (r != (i64)len) {
            put_str("[nic] FAILED: frame send returned ");
            u32 e = (u32)(-r);
            put_hexbyte(e >> 8);
            put_hexbyte(e & 0xFF);
            put_str("\n");
            sys3(SYS_EXIT, 8, 0);
        }
    }
    put_str("[nic] tx 3 frames ok: 60+100+300=460B, DD all set\n");

    put_str("[nic] ok: e1000 tx verified\n");
    sys3(SYS_EXIT, 7, 0);
}
