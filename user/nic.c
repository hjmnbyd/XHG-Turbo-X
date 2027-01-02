/* XHG Turbo X V0.52 — user-space minimal network stack demo (lingguang
 * rewrite). Asks the kernel for the e1000 probe results (NETINFO=41),
 * pushes three raw Ethernet frames out via NETSEND=42, then runs two
 * real protocol round trips entirely from ring 3:
 *   ARP  — broadcast "who has 10.0.2.2?", cache the gateway MAC from
 *          the genuine reply (NETRECV=43);
 *   ICMP — build IP+ICMP echo request with proper header checksums,
 *          unicast it to the gateway's MAC, poll for the echo reply
 *          and report the round-trip time in ticks.
 * Exit 7 when all of that worked, 8 otherwise.
 */
typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;
typedef unsigned short u16;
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

#define SYS_EXIT    1
#define SYS_WRITE   2
#define SYS_TICKS   5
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

static void put_num(u64 v)
{
    char s[21];
    int i = 20;
    s[i] = 0;
    if (!v)
        s[--i] = '0';
    while (v) {
        s[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    put_str(&s[i]);
}

static u16 csum(const u8 *p, u32 n)
{
    u32 sum = 0;
    for (u32 i = 0; i + 1 < n; i += 2)
        sum += (u32)p[i] << 8 | p[i + 1];
    if (n & 1)
        sum += (u32)p[n - 1] << 8;
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return (u16)~sum;
}

/* poll one frame off the RX ring; 0 = nothing (timeout) */
static i64 recv(u8 *buf, u32 cap)
{
    return sys3(SYS_NETRECV, (u64)buf, cap);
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

    u8 mac[6];
    for (int i = 0; i < 6; i++)
        mac[i] = (u8)((v >> (8 * i)) & 0xFF);

    /* V0.50: three raw frames through the kernel TX ring. Broadcast
     * destination, our MAC as source, payload carries "XHGTX050" +
     * frame number so a host-side packet dump can verify the bytes. */
    static u8 frame[300];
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

    /* V0.52 step 1 — ARP resolve 10.0.2.2 (the QEMU slirp gateway).
     * Broadcast "who has 10.0.2.2?", poll NETRECV until the genuine
     * reply lands, cache the gateway MAC for the ICMP unicast below. */
    for (int i = 0; i < 6; i++) frame[i] = 0xFF;          /* dst: broadcast */
    for (int i = 0; i < 6; i++) frame[6 + i] = mac[i];    /* src: us */
    frame[12] = 0x08; frame[13] = 0x06;                   /* ethertype: ARP */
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
    u8 gw[6];
    int got_reply = 0;
    for (int attempt = 0; attempt < 8 && !got_reply; attempt++) {
        i64 n = recv(inbuf, sizeof(inbuf));
        if (n <= 42)                                      /* timeout/too short */
            continue;
        if (inbuf[12] != 0x08 || inbuf[13] != 0x06)       /* ethertype ARP */
            continue;
        if (inbuf[20] != 0x00 || inbuf[21] != 0x02)       /* oper: reply */
            continue;
        if (inbuf[28] != 10 || inbuf[29] != 0 ||          /* sender 10.0.2.2 */
            inbuf[30] != 2 || inbuf[31] != 2)
            continue;
        for (int i = 0; i < 6; i++)
            gw[i] = inbuf[22 + i];
        put_str("[nic] arp reply after ");
        put_num((u64)attempt);
        put_str(" extra poll(s), gateway MAC ");
        for (int i = 0; i < 6; i++) {
            if (i) put_str(":");
            put_hexbyte(gw[i]);
        }
        put_str("\n");
        got_reply = 1;
    }
    if (!got_reply) {
        put_str("[nic] FAILED: no ARP reply from 10.0.2.2 (rx ring silent)\n");
        sys3(SYS_EXIT, 8, 0);
    }
    put_str("[nic] ok: e1000 rx verified (arp reply from 10.0.2.2)\n");

    /* V0.52 step 2 — ICMP echo: ping 10.0.2.2 through the real stack.
     * Build Ethernet | IPv4 | ICMP echo request with proper checksums,
     * unicast to the gateway MAC, poll for the echo reply and time the
     * round trip in kernel ticks. */
    enum { ICMP_LEN = 14 + 20 + 8 + 32 };                 /* eth+ip+icmp+payload */
    for (int i = 0; i < 6; i++) frame[i] = gw[i];         /* dst: gateway */
    for (int i = 0; i < 6; i++) frame[6 + i] = mac[i];    /* src: us */
    frame[12] = 0x08; frame[13] = 0x00;                   /* ethertype: IPv4 */

    u8 *ip = frame + 14;
    ip[0] = 0x45;                                         /* v4, IHL 5 */
    ip[1] = 0x00;                                         /* TOS */
    ip[2] = 0x00; ip[3] = (u8)(20 + 8 + 32);              /* total length */
    ip[4] = 0x00; ip[5] = 0x01;                           /* id */
    ip[6] = 0x00; ip[7] = 0x00;                           /* no fragmentation */
    ip[8] = 64;                                           /* TTL */
    ip[9] = 1;                                            /* proto: ICMP */
    ip[10] = 0; ip[11] = 0;                               /* checksum later */
    ip[12] = 10; ip[13] = 0; ip[14] = 2; ip[15] = 15;     /* src 10.0.2.15 */
    ip[16] = 10; ip[17] = 0; ip[18] = 2; ip[19] = 2;      /* dst 10.0.2.2 */
    {
        u16 c = csum(ip, 20);
        ip[10] = (u8)(c >> 8);
        ip[11] = (u8)(c & 0xFF);
    }

    u8 *icmp = ip + 20;
    icmp[0] = 8;                                          /* type: echo request */
    icmp[1] = 0;                                          /* code */
    icmp[2] = 0; icmp[3] = 0;                             /* checksum later */
    icmp[4] = 0x58; icmp[5] = 0x47;                       /* id: "XG" */
    icmp[6] = 0x00; icmp[7] = 0x01;                       /* seq 1 */
    for (int i = 0; i < 32; i++)
        icmp[8 + i] = (u8)('a' + (i & 15));               /* payload */
    {
        u16 c = csum(icmp, 8 + 32);
        icmp[2] = (u8)(c >> 8);
        icmp[3] = (u8)(c & 0xFF);
    }

    u64 t0 = (u64)sys3(SYS_TICKS, 0, 0);
    i64 pr = sys3(SYS_NETSEND, (u64)frame, ICMP_LEN);
    if (pr != ICMP_LEN) {
        put_str("[nic] FAILED: icmp send returned ");
        u32 e = (u32)(-pr);
        put_hexbyte(e >> 8);
        put_hexbyte(e & 0xFF);
        put_str("\n");
        sys3(SYS_EXIT, 8, 0);
    }
    put_str("[nic] icmp echo request sent: ping 10.0.2.2\n");

    int pinged = 0;
    for (int attempt = 0; attempt < 16 && !pinged; attempt++) {
        i64 n = recv(inbuf, sizeof(inbuf));
        if (n < (i64)(14 + 20 + 8))
            continue;
        if (inbuf[12] != 0x08 || inbuf[13] != 0x00)       /* ethertype IPv4 */
            continue;
        if (inbuf[14 + 9] != 1)                           /* proto: ICMP */
            continue;
        u8 *ri = inbuf + 14 + 20;                         /* ICMP header */
        if (ri[0] != 0)                                   /* type: echo reply */
            continue;
        if (ri[4] != 0x58 || ri[5] != 0x47 || ri[6] != 0x00 || ri[7] != 0x01)
            continue;                                     /* our id+seq */
        if (inbuf[14 + 12] != 10 || inbuf[14 + 13] != 0 ||
            inbuf[14 + 14] != 2 || inbuf[14 + 15] != 2)
            continue;                                     /* from 10.0.2.2 */
        u64 t1 = (u64)sys3(SYS_TICKS, 0, 0);
        put_str("[nic] icmp echo reply after ");
        put_num((u64)attempt);
        put_str(" extra poll(s), rtt ");
        put_num(t1 - t0);
        put_str(" ticks\n");
        pinged = 1;
    }
    if (!pinged) {
        put_str("[nic] FAILED: no ICMP echo reply from 10.0.2.2\n");
        sys3(SYS_EXIT, 8, 0);
    }

    put_str("[nic] ok: e1000 tx verified\n");
    put_str("[nic] ok: user-space net stack verified (arp + icmp ping 10.0.2.2)\n");
    sys3(SYS_EXIT, 7, 0);
}
