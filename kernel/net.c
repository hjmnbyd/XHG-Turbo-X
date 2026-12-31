/* XHG Turbo X V0.49 — e1000 NIC probe (lingguang rewrite).
 * First slice of the network roadmap: find the Intel 82540EM
 * (QEMU's e1000) on PCI bus 0, map its MMIO BAR into the page
 * tables, and read the MAC address out of the EEPROM through the
 * EERD register. No DMA, no interrupts, no transmit path yet —
 * this round only proves the device is there and readable.
 *
 * Page-table note: the e1000 MMIO BAR lives in the top 1GB window
 * (same PML4[0]/PDPT entry region as QEMU's VGA LFB). console.c's
 * fb_map() already hangs a PD at 0x7000 off PDPT[3] for the
 * framebuffer; net_init() runs after console_init(), so we simply
 * add one 2MiB PDE to that same PD (never zeroing it) instead of
 * claiming a fresh one — two devices, one window, no clashes.
 */
#include "xhg.h"

#define PCI_CONFIG_ADDR 0xCF8
#define PCI_CONFIG_DATA 0xCFC

#define E1000_VENDOR 0x8086
#define E1000_DEVICE 0x100E            /* 82540EM (QEMU -device e1000) */

#define E1000_EERD 0x0014              /* EEPROM read register */
#define EERD_START 0x1u
#define EERD_DONE  0x10u

static u8 nic_mac[6];
static int nic_present = 0;
static u32 nic_bar = 0;

static inline void outl(u16 p, u32 v){ asm volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline u32   inl(u16 p){ u32 v; asm volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }

static u32 pci_read32(u8 bus, u8 dev, u8 fn, u8 off)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)fn << 8) | (off & 0xFC);
    outl(PCI_CONFIG_ADDR, addr);
    return inl(PCI_CONFIG_DATA);
}

static void pci_write32(u8 bus, u8 dev, u8 fn, u8 off, u32 val)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11) |
               ((u32)fn << 8) | (off & 0xFC);
    outl(PCI_CONFIG_ADDR, addr);
    outl(PCI_CONFIG_DATA, val);
}

/* Map one 2MiB page covering the MMIO BAR. The framebuffer PD at
 * 0x7000 owns PDPT[3] (the top-1GB window the VGA LFB lives in);
 * the e1000 BAR is in the same window, so we add our PDE to that
 * same PD. Only our own index is touched — the fb entries stay. */
static void net_map_mmio(u32 phys)
{
    volatile u64 *pdpt = (volatile u64 *)0x2000UL;
    volatile u64 *pd;
    u64 i3 = (phys >> 30) & 511;
    u64 i2 = (phys >> 21) & 511;
    /* 2MiB-align the base (six F's!). A 5-F mask let the e1000's
     * 128KiB-aligned BAR through, leaving bits 20:13 — reserved in a
     * 2MiB PDE — set, and the CPU faulted with RSVD on first access.
     * The VGA LFB only ever worked because its BAR happens to be
     * 2MiB-aligned. */
    u64 base2m = phys & ~0x1FFFFFULL;

    if (i3 == 3 && (pdpt[3] & 0x7) == 0x7) {
        pd = (volatile u64 *)0x7000UL;         /* share the fb PD */
    } else {
        pd = (volatile u64 *)0x6000UL;         /* spare page-table page */
        for (int i = 0; i < 512; i++)
            pd[i] = 0;
        pdpt[i3] = (u64)0x6000 | 0x07;         /* P|W|U */
    }
    pd[i2] = base2m | 0x87;                    /* P|W|U|2MiB */

    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    asm volatile("mov %0, %%cr3" :: "r"(cr3));
}

/* Read one 16-bit word from the EEPROM via EERD. QEMU completes
 * the read quickly; the spin limit is a hang guard, not timing. */
static int eerd_word(volatile u32 *mmio, u32 word, u32 *out)
{
    mmio[E1000_EERD / 4] = EERD_START | (word << 8);
    for (u64 i = 0; i < 1000000; i++) {
        u32 v = mmio[E1000_EERD / 4];
        if (v & EERD_DONE) {
            *out = (v >> 16) & 0xFFFFu;
            return 0;
        }
    }
    return -1;
}

static void put_hexbyte(u8 b)
{
    static const char h[] = "0123456789abcdef";
    char s[3] = { h[b >> 4], h[b & 15], 0 };
    console_puts(s);
}

void net_init(void)
{
    /* scan bus 0 for the e1000 (QEMU puts it at 00:03.0 by default) */
    u8 dev, hit = 0xFF;
    for (dev = 0; dev < 32; dev++) {
        u32 id = pci_read32(0, dev, 0, 0x00);
        u32 vendor = id & 0xFFFFu;
        if (vendor == 0xFFFFu)
            continue;
        if (vendor == E1000_VENDOR && (id >> 16) == E1000_DEVICE) {
            hit = dev;
            break;
        }
    }
    if (hit == 0xFF) {
        console_puts("[net] no e1000 on PCI bus 0\n");
        return;
    }

    /* enable I/O + memory decode + bus mastering (BIOS may have it
     * off; read-modify-write keeps the rest of the command word) */
    u32 cmd = pci_read32(0, hit, 0, 0x04) & 0xFFFFu;
    cmd |= 0x7;                                /* IO | MEM | MASTER */
    pci_write32(0, hit, 0, 0x04, cmd);

    u32 bar = pci_read32(0, hit, 0, 0x10) & 0xFFFFFFF0u;
    if (bar == 0) {
        console_puts("[net] e1000 found but BAR0 is zero\n");
        return;
    }
    nic_bar = bar;

    /* below the identity-mapped 1GB no mapping is needed */
    if (bar >= 0x40000000u)
        net_map_mmio(bar);

    volatile u32 *mmio = (volatile u32 *)(u64)bar;
    u32 w0, w1, w2;
    if (eerd_word(mmio, 0, &w0) || eerd_word(mmio, 1, &w1) ||
        eerd_word(mmio, 2, &w2)) {
        console_puts("[net] e1000 EEPROM read timed out\n");
        return;
    }
    nic_mac[0] = (u8)(w0 & 0xFF);  nic_mac[1] = (u8)(w0 >> 8);
    nic_mac[2] = (u8)(w1 & 0xFF);  nic_mac[3] = (u8)(w1 >> 8);
    nic_mac[4] = (u8)(w2 & 0xFF);  nic_mac[5] = (u8)(w2 >> 8);
    nic_present = 1;

    console_puts("[net] e1000 at 00:");
    put_hexbyte(hit);
    console_puts(".0, MMIO 0x");
    for (int i = 3; i >= 0; i--)
        put_hexbyte((u8)((bar >> (i * 8)) & 0xFF));
    console_puts(", MAC ");
    for (int i = 0; i < 6; i++) {
        if (i) console_puts(":");
        put_hexbyte(nic_mac[i]);
    }
    console_puts("\n");
}

/* NETINFO: out[0] = MAC bytes 0-5 | present flag in byte 6,
 * out[1] = MMIO BAR physical. Returns 0 when a NIC was probed. */
i64 net_info(u64 *out)
{
    if (out == 0)
        return (i64)XHG_EINVAL;
    u64 v = 0;
    for (int i = 0; i < 6; i++)
        v |= (u64)nic_mac[i] << (8 * i);
    v |= (u64)(nic_present ? 1 : 0) << 48;
    out[0] = v;
    out[1] = nic_bar;
    return nic_present ? 0 : (i64)XHG_ENOSYS;
}
