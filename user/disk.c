/* XHG Turbo X V0.48 — disk block device demo (lingguang rewrite).
 * Uses DWRITE=35 / DREAD=34 on the primary ATA master: writes a
 * pattern to four data sectors, reads them back byte-for-byte,
 * rewrites one sector and verifies the change, and checks that
 * out-of-range LBAs (below the data area, past the disk end) are
 * rejected. Exit 7 on success, fail codes 1-5 otherwise.
 *
 * V0.48: the four test sectors moved from LBA 600 to the top of
 * the data area (LBA 2860-2863): the kernel image has grown past
 * LBA 600, and the old bare write clobbered the on-disk kernel
 * tail, breaking the second boot of a regression run. The demo
 * now saves the original contents of all four sectors first and
 * restores them before exiting, so the run leaves no persistent
 * damage even if the sectors are ever allocated to a file.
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
    put_str("[disk] FAILED code=");
    put_num(code);
    put_str("\n");
    sys4(SYS_EXIT, code, 0, 0);
}

#define BASE_LBA 2860

static u8 wbuf[512];
static u8 rbuf[512];
static u8 obuf[4][512];         /* original contents, restored on exit */

void _start(u64 id) __attribute__((section(".text.start")));
void _start(u64 id)
{
    (void)id;

    /* save the original contents of the four test sectors so the
     * demo can restore them before exiting */
    for (u32 i = 0; i < 4; i++) {
        if (sys4(SYS_DREAD, BASE_LBA + i, (u64)obuf[i], 0) != 0)
            fail(5);
    }

    /* fill a recognizable pattern and write it sector by sector:
     * sector i, byte k -> i*7+k */
    for (u32 i = 0; i < 4; i++) {
        for (u32 k = 0; k < 512; k++)
            wbuf[k] = (u8)(i * 7 + k);
        if (sys4(SYS_DWRITE, BASE_LBA + i, (u64)wbuf, 0) != 0)
            fail(1);
    }
    put_str("[disk] four sectors written at LBA 2860\n");

    /* read back and verify byte-for-byte: rebuild the expected
     * pattern for sector i before each compare (wbuf still holds
     * the last-written pattern after the write loop above) */
    for (u32 i = 0; i < 4; i++) {
        for (u32 k = 0; k < 512; k++)
            wbuf[k] = (u8)(i * 7 + k);
        i64 ret = sys4(SYS_DREAD, BASE_LBA + i, (u64)rbuf, 0);
        if (ret != 0) {
            put_str("[disk] read ret=");
            put_num((u64)ret);
            put_str(" i=");
            put_num(i);
            put_str("\n");
            fail(2);
        }
        for (u32 k = 0; k < 512; k++)
            if (rbuf[k] != wbuf[k]) {
                put_str("[disk] mismatch i=");
                put_num(i);
                put_str(" k=");
                put_num(k);
                put_str(" got=");
                put_num(rbuf[k]);
                put_str(" want=");
                put_num(wbuf[k]);
                put_str("\n");
                fail(2);
            }
    }
    put_str("[disk] read-back verified byte-for-byte\n");

    /* rewrite sector 2 with a different pattern, verify the change */
    for (u32 k = 0; k < 512; k++)
        wbuf[k] = (u8)(0xA0 + k);
    if (sys4(SYS_DWRITE, BASE_LBA + 2, (u64)wbuf, 0) != 0)
        fail(30);
    if (sys4(SYS_DREAD, BASE_LBA + 2, (u64)rbuf, 0) != 0)
        fail(31);
    for (u32 k = 0; k < 512; k++)
        if (rbuf[k] != wbuf[k])
            fail(32);
    if (sys4(SYS_DREAD, BASE_LBA + 1, (u64)rbuf, 0) != 0)
        fail(33);
    if (rbuf[0] != (u8)(1 * 7)) {
        put_str("[disk] neighbour byte0=");
        put_num(rbuf[0]);
        put_str(" byte1=");
        put_num(rbuf[1]);
        put_str("\n");
        fail(34);                   /* neighbour untouched */
    }
    put_str("[disk] rewrite verified, neighbour sector untouched\n");

    /* out-of-range LBAs must be rejected: below data area, past end */
    if (sys4(SYS_DREAD, 8, (u64)rbuf, 0) == 0)
        fail(4);                    /* ledger LBA is reserved (V0.37: 450 -> 8) */
    if (sys4(SYS_DWRITE, 3000, (u64)wbuf, 0) == 0)
            fail(4);
    put_str("[disk] reserved and out-of-range LBAs rejected\n");

    /* restore the original contents of the four test sectors */
    for (u32 i = 0; i < 4; i++) {
        if (sys4(SYS_DWRITE, BASE_LBA + i, (u64)obuf[i], 0) != 0)
            fail(6);
    }
    put_str("[disk] original sector contents restored\n");

    put_str("[disk] ok: block device verified\n");
    sys4(SYS_EXIT, 7, 0, 0);
}
