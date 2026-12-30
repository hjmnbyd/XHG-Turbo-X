/* XHG Turbo X V0.27 — ATA PIO block device (lingguang rewrite).
 * First block layer for the storage roadmap: single-sector read and
 * write on the primary ATA master (the boot disk itself). The image
 * below the boot stages is reserved — stage1/stage2/kernel/ledger
 * live in the low LBAs — so user data starts at DATA_LBA and the
 * driver refuses anything outside [DATA_LBA, SECTOR_COUNT).
 * PIO with busy-wait, no interrupts, no DMA: same style as the
 * ledger writer, now with a real read path.
 */
#include "xhg.h"

#define ATA_ERROR      0x1F1
#define ATA_DATA       0x1F0
#define ATA_SECCOUNT   0x1F2
#define ATA_LBA_LO     0x1F3
#define ATA_LBA_MID    0x1F4
#define ATA_LBA_HI     0x1F5
#define ATA_DRIVE      0x1F6
#define ATA_STATUS     0x1F7
#define ATA_CMD_READ   0x20
#define ATA_CMD_WRITE  0x30
#define ATA_CMD_FLUSH  0xE7

/* 1.44MB floppy image geometry: 2880 sectors of 512 bytes. The low
 * region holds boot stages, the ledger (LBA 8) and the kernel
 * image (LBA 9 up to 511). */
#define SECTOR_COUNT   2880
#define DATA_LBA       512

static inline void outb(u16 p, u8 v){ asm volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline u8   inb(u16 p){ u8 v; asm volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline void outsw_rep(u16 p, const void *buf, int words)
{
    asm volatile("rep outsw" : "+S"(buf), "+c"(words) : "d"(p) : "memory");
}
static inline void insw_rep(u16 p, void *buf, int words)
{
    asm volatile("rep insw" : "+D"(buf), "+c"(words) : "d"(p) : "memory");
}

static u32 cur_lba;
static const char *cur_op;
static const char *cur_step;

static void ata_fail(const char *what, u8 st)
{
    console_puts("[ata] ");
    console_puts(cur_op ? cur_op : "?");
    console_puts(" lba=");
    console_puthex(cur_lba);
    console_puts(" ");
    console_puts(cur_step ? cur_step : "?");
    console_puts(" ");
    console_puts(what);
    console_puts(" st=");
    console_puthex(st);
    console_puts(" err=");
    console_puthex(inb(ATA_ERROR));
    console_puts("\n");
}

#define ATA_WAIT_LOOPS 500000000u

static int ata_wait_not_busy(void)
{
    for (u32 i = 0; i < ATA_WAIT_LOOPS; i++)
        if (!(inb(ATA_STATUS) & 0x80))   /* BSY clear */
            return 0;
    ata_fail("timeout-busy", inb(ATA_STATUS));
    return -1;
}

static int ata_wait_drq(void)
{
    for (u32 i = 0; i < ATA_WAIT_LOOPS; i++) {
        u8 st = inb(ATA_STATUS);
        if (st & 0x80)                   /* BSY: keep waiting */
            continue;
        if (st & 0x01 || st & 0x20) {    /* ERR or DF */
            ata_fail((st & 0x01) ? "err" : "df", st);
            return -1;
        }
        if (st & 0x08)                   /* DRQ set: data ready */
            return 0;
    }
    ata_fail("timeout-drq", inb(ATA_STATUS));
    return -1;
}

static void ata_setup_lba_n(u32 lba, u32 n)
{
    outb(ATA_DRIVE, 0xE0 | ((lba >> 24) & 0x0F));
    outb(ATA_SECCOUNT, n & 0xFF);
    outb(ATA_LBA_LO, lba & 0xFF);
    outb(ATA_LBA_MID, (lba >> 8) & 0xFF);
    outb(ATA_LBA_HI, (lba >> 16) & 0xFF);
}

static void ata_setup_lba(u32 lba)
{
    ata_setup_lba_n(lba, 1);
}

i64 ata_read_sector(u32 lba, u8 *buf)
{
    return ata_read_sectors(lba, buf, 1);
}

i64 ata_write_sector(u32 lba, const u8 *buf)
{
    return ata_write_sectors(lba, buf, 1);
}

/* V0.46: multi-sector transfer. One command carries up to 255
 * consecutive sectors; the write path issues a single FLUSH for the
 * whole batch instead of one per sector (the old per-sector flush was
 * the dominant cost of every XDFS write). The caller must guarantee
 * the buffer holds n*512 bytes and the LBAs are contiguous. */
i64 ata_read_sectors(u32 lba, u8 *buf, u32 n)
{
    if (buf == 0 || n == 0 || n > 255 ||
        lba < DATA_LBA || lba + n > SECTOR_COUNT)
        return -1;
    cur_lba = lba; cur_op = "rdn"; cur_step = "pre";
    if (ata_wait_not_busy() != 0)
        return -1;
    ata_setup_lba_n(lba, n);
    outb(ATA_STATUS, ATA_CMD_READ);
    for (u32 s = 0; s < n; s++) {
        cur_step = "drq";
        if (ata_wait_drq() != 0)
            return -1;
        insw_rep(ATA_DATA, buf + (u32)s * 512, 256);
    }
    return 0;
}

i64 ata_write_sectors(u32 lba, const u8 *buf, u32 n)
{
    if (buf == 0 || n == 0 || n > 255 ||
        lba < DATA_LBA || lba + n > SECTOR_COUNT)
        return -1;
    cur_lba = lba; cur_op = "wrn"; cur_step = "pre";
    if (ata_wait_not_busy() != 0)
        return -1;
    ata_setup_lba_n(lba, n);
    outb(ATA_STATUS, ATA_CMD_WRITE);
    for (u32 s = 0; s < n; s++) {
        cur_step = "drq";
        if (ata_wait_drq() != 0)
            return -1;
        outsw_rep(ATA_DATA, buf + (u32)s * 512, 256);
    }
    /* the device raises BSY while it finishes the batch — wait for it
     * before the single FLUSH, exactly like the single-sector path */
    cur_step = "post";
    if (ata_wait_not_busy() != 0)
        return -1;
    outb(ATA_STATUS, ATA_CMD_FLUSH);
    cur_step = "flush";
    if (ata_wait_not_busy() != 0)
        return -1;
    return 0;
}
