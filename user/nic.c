/* XHG Turbo X V0.51 — NIC TX+RX demo (lingguang rewrite).
 * Asks the kernel for the e1000 probe results (NETINFO=41), prints
 * the MAC address plus the MMIO BAR, pushes three real Ethernet
 * frames out the kernel TX ring via NETSEND=42, then proves the
 * receive path: broadcast a 60-byte ARP request for the QEMU slirp
 * gateway (10.0.2.2) and poll NETRECV=43 until the reply lands —
 * a genuine round trip with a real peer answering on the wire.
 * Exit 7 when all of that worked, 8 otherwise.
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
#define SYS_NETRECV 43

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

    /* V0.51: prove the receive path with a real ARP round trip.
     * Broadcast "who has 10.0.2.2?" (the QEMU slirp gateway), then
     * poll NETRECV until the reply comes back with oper=2 and the
     * gateway's MAC in the sender field. slirp always answers ARP
     * for 10.0.2.2, so silence means our RX ring is broken. */
    for (int i = 0; i < 6; i++) frame[i] = 0xFF;          /* dst: broadcast */
    for (int i = 0; i < 6; i++) frame[6 + i] = mac[i];    /* src: us */
    frame[12] = 0x08; frame[13] = 0x06;                   /* ethertype: ARP */
    /* ARP request body starts at 14 */
    frame[14] = 0x00; frame[15] = 0x01;                   /* htype: ethernet */
    frame[16] = 0x08; frame[17] = 0x00;                   /* ptype: IPv4 */
    frame[18] = 6;                                        /* hlen */
    frame[19] = 4;                                        /* plen */
    frame[20] = 0x00; frame[21] = 0x01;                   /* oper: request */
    for (int i = 0; i < 6; i++) frame[22 + i] = mac[i];   /* sender hw */
    frame[28] = 10; frame[29] = 0;                        /* spa 10.0.2.15 */
    frame[30] = 2;  frame[31] = 15;
    for (int i = 0; i < 6; i++) frame[32 + i] = 0;        /* target hw: N/A */
    frame[38] = 10; frame[39] = 0;                        /* tpa 10.0.2.2 */
    frame[40] = 2;  frame[41] = 2;
    for (u32 b = 42; b < 60; b++) frame[b] = 0;           /* pad to 60B */
    i64 ar = sys3(SYS_NETSEND, (u64)frame, 60);
    if (ar != 60) {
        put_str("[nic] FAILED: arp request send returned ");
        u32 e = (u32)(-ar);
        put_hexbyte(e >> 8);
        put_hexbyte(e & 0xFF);
        put_str("\n");
        sys3(SYS_EXIT, 8, 0);
    }
    put_str("[nic] arp request sent: who-has 10.0.2.2\n");

    static u8 inbuf[2048];
    int got_reply = 0;
    for (int attempt = 0; attempt < 4 && !got_reply; attempt++) {
        i64 n = sys3(SYS_NETRECV, (u64)inbuf, sizeof(inbuf));
        if (n <= 42)                                      /* timeout/too short */
            continue;
        /* ethertype must be ARP (0x0806) */
        if (inbuf[12] != 0x08 || inbuf[13] != 0x06)
            continue;
        /* oper must be reply (2) and sender IP must be 10.0.2.2 */
        if (inbuf[20] != 0x00 || inbuf[21] != 0x02)
            continue;
        if (inbuf[28] != 10 || inbuf[29] != 0 ||
            inbuf[30] != 2 || inbuf[31] != 2)
            continue;
        put_str("[nic] arp reply after ");
        put_hexbyte((u32)attempt);
        put_str(" extra poll(s), sender MAC ");
        for (int i = 0; i < 6; i++) {
            if (i) put_str(":");
            put_hexbyte(inbuf[22 + i]);
        }
        put_str("\n");
        got_reply = 1;
    }
    if (!got_reply) {
        put_str("[nic] FAILED: no ARP reply from 10.0.2.2 (rx ring silent)\n");
        sys3(SYS_EXIT, 8, 0);
    }

    put_str("[nic] ok: e1000 tx verified\n");
    put_str("[nic] ok: e1000 rx verified (arp reply from 10.0.2.2)\n");
    sys3(SYS_EXIT, 7, 0);
}
