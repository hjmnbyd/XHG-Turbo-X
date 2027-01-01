/* XHG Turbo X V0.50 — e1000 legacy TX descriptor ring (lingguang rewrite).
 * V0.49 proved the device (probe + MAC); this round the kernel can
 * actually push bytes onto the wire: a small legacy transmit ring of
 * 8 descriptors with per-descriptor bounce buffers, a synchronous
 * send (queue, bump TDT, wait for the DD bit), the NETSEND syscall
 * (42) for ring 3, and the nic demo sending real Ethernet frames.
 * No interrupts, no receive path yet — one thing per round.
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

/* V0.50: transmit register set + legacy descriptor ring */
#define E1000_TCTL 0x0400              /* transmit control */
#define E1000_TDBAL 0x3800             /* TX descriptor base low */
#define E1000_TDBAH 0x3804             /* TX descriptor base high */
#define E1000_TDLEN 0x3808             /* TX descriptor ring length */
#define E1000_TDH   0x3810             /* TX descriptor head (hw) */
#define E1000_TDT   0x3818             /* TX descriptor tail (sw) */

#define TX_RING_N   8                  /* descriptors on the ring */
#define TX_BUF_SZ   2048               /* bounce buffer per descriptor */
#define TX_SPIN_MAX 50000000ull        /* DD wait hang guard */

/* legacy TX descriptor: 16 bytes, no extension (DEXT=0) */
typedef struct {
    volatile u64 addr;
    volatile u16 length;
    volatile u8  cso;
    volatile u8  cmd;
    volatile u8  status;
    volatile u8  css;
    volatile u16 special;
} tx_desc_t;

/* kernel .bss sits in the identity-mapped low 1GB, so virtual ==
 * physical and the device can DMA straight into these buffers */
static tx_desc_t tx_ring[TX_RING_N] __attribute__((aligned(16)));
static u8 tx_bufs[TX_RING_N][TX_BUF_SZ];
static u32 tx_tail = 0;
static u32 tx_sent = 0;

static u8 nic_mac[6];
static int nic_present = 0;
static u32 nic_bar = 0;

/* V0.50: the kernel window is KASLR-mapped — virtual [0x4000000, ...)
 * aliases a random physical copy made by stage2 — so kernel pointers
 * are NOT DMA addresses. Translate through the very page tables that
 * create the alias; low memory is identity-mapped, so the table pages
 * themselves are directly reachable. Returns 0 on a hole. */
static u64 kv_to_phys(u64 va)
{
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    u64 *pml4 = (u64 *)(u64)(cr3 & ~0xFFFULL);
    u64 e = pml4[(va >> 39) & 511];
    if (!(e & 1))
        return 0;
    u64 *pdpt = (u64 *)(u64)(e & ~0xFFFULL);
    e = pdpt[(va >> 30) & 511];
    if (!(e & 1))
        return 0;
    u64 *pd = (u64 *)(u64)(e & ~0xFFFULL);
    e = pd[(va >> 21) & 511];
    if (e & 0x80)                              /* 2MiB leaf */
        return (e & ~0x1FFFFFULL) | (va & 0x1FFFFF);
    if (!(e & 1))
        return 0;
    u64 *pt = (u64 *)(u64)(e & ~0xFFFULL);
    e = pt[(va >> 12) & 511];
    return (e & ~0xFFFULL) | (va & 0xFFFULL);
}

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

    /* V0.50: bring up the legacy transmit ring. Buffers are static
     * kernel .bss — KASLR-aliased, so every DMA address goes through
     * kv_to_phys(). Mark every descriptor done up front so the first
     * reuse-wait never spins. */
    u64 ring_phys = kv_to_phys((u64)tx_ring);
    for (int i = 0; i < TX_RING_N; i++) {
        tx_ring[i].addr = kv_to_phys((u64)tx_bufs[i]);
        tx_ring[i].length = 0;
        tx_ring[i].cso = 0;
        tx_ring[i].cmd = 0;
        tx_ring[i].status = 1;                 /* DD: slot free */
        tx_ring[i].css = 0;
        tx_ring[i].special = 0;
    }
    tx_tail = 0;
    mmio[E1000_TDBAL / 4] = (u32)ring_phys;
    mmio[E1000_TDBAH / 4] = (u32)(ring_phys >> 32);
    mmio[E1000_TDLEN / 4] = TX_RING_N * 16;
    mmio[E1000_TDH / 4] = 0;
    mmio[E1000_TDT / 4] = 0;
    /* EN | PSP | CT=0x10 | COLD=0x40 (full-duplex collision distance) */
    mmio[E1000_TCTL / 4] = 0x2u | 0x10u | 0x100u | (0x40u << 10);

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

/* V0.50: synchronous send over the legacy TX ring. Copies len bytes
 * into the next bounce buffer, fills the descriptor (EOP|IFCS|RS),
 * bumps TDT so the device DMAs the frame out, then spins on the DD
 * bit before reusing the slot. Returns len, or a negative errno. */
i64 net_send(const u8 *buf, u32 len)
{
    if (!nic_present)
        return (i64)XHG_ENOSYS;
    if (buf == 0 || len == 0 || len > TX_BUF_SZ)
        return (i64)XHG_EINVAL;

    u32 i = tx_tail;
    u8 *dst = tx_bufs[i];
    for (u32 b = 0; b < len; b++)
        dst[b] = buf[b];

    tx_ring[i].length = (u16)len;
    tx_ring[i].cso = 0;
    tx_ring[i].css = 0;
    tx_ring[i].special = 0;
    tx_ring[i].cmd = 0x0Bu;                    /* EOP | IFCS | RS */
    tx_ring[i].status = 0;                     /* hand the slot to hw */

    u32 next = (i + 1) % TX_RING_N;
    tx_tail = next;
    volatile u32 *mmio = (volatile u32 *)(u64)nic_bar;
    mmio[E1000_TDT / 4] = next;                /* kick: hw DMAs the frame */

    for (u64 spins = 0; !(tx_ring[i].status & 1); spins++) {
        if (spins > TX_SPIN_MAX)
            return (i64)XHG_ERANGE;            /* device never finished */
    }
    tx_sent++;
    return (i64)len;
}
