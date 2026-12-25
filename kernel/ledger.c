/* XHG Turbo X V0.4 — boot ledger self-clearing.
 * stage2 marks "attempted" (fail_count=1) before handing control over;
 * a healthy kernel clears the ledger so the next boot skips the repair
 * countdown. Ledger lives at disk LBA 8 (V0.37: moved from LBA 450 —
 * the kernel image outgrew that sector; LBA 4..8 is the stage2 pad,
 * permanently reserved), mirror in RAM at 0x5A00.
 * ATA PIO write, ports 0x1F0-0x1F7 (identity-mapped I/O, no paging needed).
 */
#include "xhg.h"

#define LEDGER_RAM  0x5A00
#define LEDGER_LBA  8
#define LEDGER_MAGIC 0x58475358u

static inline void outb(u16 p, u8 v){ asm volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline u8   inb(u16 p){ u8 v; asm volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline void outsw_rep(u16 p, const void *buf, int words)
{
    asm volatile("rep outsw" : "+S"(buf), "+c"(words) : "d"(p) : "memory");
}

static u8 sector[512];

static void ata_wait_ready(void)
{
    for (int i = 0; i < 100000; i++) {
        if (!(inb(0x1F7) & 0x80))   /* BSY clear */
            return;
    }
}

void ledger_clear(void)
{
    const volatile u8 *ram = (const volatile u8 *)LEDGER_RAM;

    for (int i = 0; i < 512; i++)
        sector[i] = 0;
    u32 magic = (u32)ram[0] | ((u32)ram[1] << 8) | ((u32)ram[2] << 16)
              | ((u32)ram[3] << 24);
    if (magic != LEDGER_MAGIC)
        return;                     /* no ledger, nothing to clear */
    for (int i = 0; i < 4; i++)
        sector[i] = ram[i];
    /* fail_count = 0, expected = actual checksum = 0 (fresh state) */
    sector[4] = sector[5] = sector[6] = sector[7] = 0;
    sector[8] = sector[9] = sector[10] = sector[11] = 0;
    sector[12] = sector[13] = sector[14] = sector[15] = 0;

    ata_wait_ready();
    outb(0x1F6, 0xE0 | ((LEDGER_LBA >> 24) & 0x0F));
    outb(0x1F2, 1);
    outb(0x1F3, LEDGER_LBA & 0xFF);
    outb(0x1F4, (LEDGER_LBA >> 8) & 0xFF);
    outb(0x1F5, (LEDGER_LBA >> 16) & 0xFF);
    outb(0x1F7, 0x30);              /* write sectors */
    ata_wait_ready();
    outsw_rep(0x1F0, sector, 256);
    outb(0x1F7, 0xE7);              /* flush cache */
    ata_wait_ready();
}
