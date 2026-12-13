/* XHG Turbo X V0.12 — HOTP-TurboX demo (lingguang rewrite).
 * RFC 4226-style one-time passwords, but the HMAC inside is built on
 * XHG-Hash-256 (Turbo X's own hash), not SHA-256.  Counter comes from
 * the kernel tick clock (XHG_SYS_TICKS / 100 = seconds since boot).
 *
 *   code(n) = truncate(HMAC-TurboX(key, u64be(n))) mod 10^6
 *
 * Everything is self-contained: freestanding, no libc, no .bss (the
 * user link script keeps the binary flat).  The demo key is a public
 * test value, never a real secret.
 */
typedef unsigned long u64;
typedef unsigned int  u32;
typedef unsigned char u8;

#define XHG_SYS_WRITE 2
#define XHG_SYS_EXIT  1
#define XHG_SYS_TICKS 5

static void sys_write(const char *s, u64 len)
{
    u64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(XHG_SYS_WRITE), "D"((u64)s), "S"(len)
                 : "memory");
    (void)ret;
}

static u64 sys_ticks(void)
{
    u64 ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(XHG_SYS_TICKS));
    return ret;
}

static void sys_exit(u64 code)
{
    asm volatile("int $0x80" :: "a"(XHG_SYS_EXIT), "D"(code));
}

static void puts(const char *s)
{
    u64 n = 0;
    while (s[n])
        n++;
    sys_write(s, n);
}

static void putu64(u64 v)
{
    char buf[21];
    int i = (int)sizeof(buf);
    buf[--i] = '\0';
    if (v == 0)
        buf[--i] = '0';
    while (v) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    puts(&buf[i]);
}

/* ---- XHG-Hash-256 (Turbo X) ---- */

static const u32 TX_IV[8] = {
    0x306FE0A3u, 0x50EA39FCu, 0x7ECF2D7Fu, 0xA0675250u,
    0xD2378F80u, 0xE619A6F9u, 0x07D1AD9Cu, 0x1679E7CDu,
};

static const u32 TX_K[64] = {
    0x2611186Bu,0x3EE8390Du,0x6135F68Du,0x79CC4519u,
    0x9D8A7A87u,0xAB9750F4u,0xC328BCAEu,0xCD4EC427u,
    0xDF469D1Fu,0xF604B088u,0xFCC25D1Bu,0x0F15A6F7u,
    0x1A04960Au,0x1F2AD772u,0x28EA9EA1u,0x365D0446u,
    0x42A47E4Du,0x46836F3Eu,0x518BF751u,0x58786EF6u,
    0x5BD0DE21u,0x656E36ECu,0x6B853653u,0x743A9E75u,
    0x7F233469u,0x8452EB05u,0x86DB0F3Bu,0x8BCDB563u,
    0x8E38E0E4u,0x92F47092u,0xA287750Au,0xA6B9C057u,
    0xACD50167u,0xAED1EAB5u,0xB86DFA02u,0xBA4A0C22u,
    0xBFC09E03u,0xC50D0FA7u,0xC87F52FDu,0xCD8B89D1u,
    0xD27461D9u,0xD40FD701u,0xDBE43234u,0xDD6AF2D8u,
    0xE06ED5ACu,0xE1EC15CDu,0xEA9D53F5u,0xF2EB85E1u,
    0xF59BE8BEu,0xF6F0782Fu,0xF9928368u,0xFD746D2Au,
    0xFEBB4B6Fu,0x04FDD1ECu,0x08A6F81Fu,0x0C3EC688u,
    0x0FC5F1DAu,0x10EF6B6Eu,0x14616DD7u,0x16A4FAFBu,
    0x17C448DAu,0x1D48E93Eu,0x24C3282Fu,0x26D93D0Au,
};

#define ROTR(x,n) (((x) >> (n)) | ((x) << (32 - (n))))
#define SIGMA0(x)   (ROTR(x,5)  ^ ROTR(x,15) ^ ((x) >> 4))
#define SIGMA1(x)   (ROTR(x,13) ^ ROTR(x,25) ^ ((x) >> 7))
#define BIGSIGMA0(x) (ROTR(x,4)  ^ ROTR(x,14) ^ ROTR(x,24))
#define BIGSIGMA1(x) (ROTR(x,3)  ^ ROTR(x,15) ^ ROTR(x,21))

static void tx_copy32(u8 out[32], const u32 h[8])
{
    for (int i = 0; i < 8; i++) {
        out[i*4]   = (u8)(h[i] >> 24);
        out[i*4+1] = (u8)(h[i] >> 16);
        out[i*4+2] = (u8)(h[i] >> 8);
        out[i*4+3] = (u8)(h[i]);
    }
}

/* len <= 96 keeps the padded message inside one 128-byte buffer. */
static void xhg_hash(const u8 *msg, u64 len, u8 out[32])
{
    u32 h[8];
    u8 buf[128];
    u64 padlen = (55 - len) % 64;   /* unsigned wrap == python mod */
    u64 total = len + 1 + padlen + 8;

    for (int i = 0; i < 8; i++)
        h[i] = TX_IV[i];
    for (u64 i = 0; i < len; i++)
        buf[i] = msg[i];
    buf[len] = 0x80;
    for (u64 i = 0; i < padlen; i++)
        buf[len + 1 + i] = 0;
    u64 bits = len * 8;
    for (int i = 0; i < 8; i++)
        buf[len + 1 + padlen + i] = (u8)(bits >> (56 - 8 * i));

    for (u64 off = 0; off < total; off += 64) {
        u32 w[64];
        const u8 *b = buf + off;
        for (int i = 0; i < 16; i++)
            w[i] = ((u32)b[i*4] << 24) | ((u32)b[i*4+1] << 16) |
                   ((u32)b[i*4+2] << 8) | (u32)b[i*4+3];
        for (int i = 16; i < 64; i++)
            w[i] = w[i-16] + SIGMA0(w[i-15]) + w[i-7] + SIGMA1(w[i-2]);

        u32 a=h[0],b2=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],hh=h[7];
        for (int i = 0; i < 64; i++) {
            u32 t1 = hh + BIGSIGMA1(e) + ((e & f) ^ (~e & g)) + TX_K[i] + w[i];
            u32 t2 = BIGSIGMA0(a) + ((a & b2) ^ (a & c) ^ (b2 & c));
            hh=g; g=f; f=e; e=d+t1; d=c; c=b2; b2=a; a=t1+t2;
        }
        h[0]+=a; h[1]+=b2; h[2]+=c; h[3]+=d;
        h[4]+=e; h[5]+=f; h[6]+=g; h[7]+=hh;
    }
    tx_copy32(out, h);
}

static void xhg_xor(u8 *dst, const u8 *src, u8 k, u64 n)
{
    for (u64 i = 0; i < n; i++)
        dst[i] = src[i] ^ k;
}

/* HMAC-TurboX: key <= 64 bytes (demo key is 6). */
static void hmac_turbox(const u8 *key, u64 klen,
                        const u8 *msg, u64 mlen, u8 out[32])
{
    u8 k[64];
    u8 inner[96];
    u8 outer[96];

    for (int i = 0; i < 64; i++)
        k[i] = 0;
    for (u64 i = 0; i < klen; i++)
        k[i] = key[i];

    xhg_xor(inner, k, 0x36, 64);
    for (u64 i = 0; i < mlen; i++)
        inner[64 + i] = msg[i];
    xhg_hash(inner, 64 + mlen, out);

    xhg_xor(outer, k, 0x5C, 64);
    for (int i = 0; i < 32; i++)
        outer[64 + i] = out[i];
    xhg_hash(outer, 96, out);
}

/* ---- HOTP (RFC 4226 truncation, 6 digits) ---- */

static u32 hotp_code(const u8 *key, u64 klen, u64 counter)
{
    u8 msg[8];
    u8 mac[32];
    for (int i = 0; i < 8; i++)
        msg[i] = (u8)(counter >> (56 - 8 * i));
    hmac_turbox(key, klen, msg, 8, mac);
    int off = mac[31] & 0x0f;
    u32 v = ((u32)mac[off] << 24) | ((u32)mac[off+1] << 16) |
            ((u32)mac[off+2] << 8) | (u32)mac[off+3];
    return (v & 0x7fffffffu) % 1000000u;
}

static void putcode(const char *label, u32 code)
{
    char buf[8];
    buf[6] = '\n';
    buf[7] = '\0';
    for (int i = 5; i >= 0; i--) {
        buf[i] = (char)('0' + code % 10);
        code /= 10;
    }
    puts(label);
    puts(buf);
}

void _start(void) __attribute__((section(".text.start")));
void _start(void)
{
    /* Public demo key only ("256256") — never a real secret. */
    static const u8 key[] = { '2','5','6','2','5','6' };

    puts("HOTP-TurboX demo: RFC 4226 codes over XHG-Hash-256\n");
    puts("key = public demo seed, counter = ticks/100 (sec since boot)\n");

    u64 base = sys_ticks() / 100;
    puts("counter base = ");
    putu64(base);
    puts("\n");

    puts("code(base)   = ");
    putcode("", hotp_code(key, sizeof(key), base));
    puts("code(base+1) = ");
    putcode("", hotp_code(key, sizeof(key), base + 1));
    puts("code(base+2) = ");
    putcode("", hotp_code(key, sizeof(key), base + 2));
    puts("same key, different counter -> different code. that is HOTP.\n");

    sys_exit(7);
}
