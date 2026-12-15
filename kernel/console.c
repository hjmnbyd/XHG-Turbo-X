/* XHG Turbo X V0.4 — early console, lingguang rewrite.
 * Two sinks, both self-contained (stage2's VBE scan fails on QEMU 8.2,
 * so the kernel lights its own display):
 *   1. COM1 serial — always works, QEMU captures it with -serial file.
 *   2. Bochs dispi 1024x768x32 linear framebuffer, 8x8 ROM font
 *      (stage2 parked it at physical 0x5000) drawn at 2x scale.
 * The framebuffer lives above 4GB in QEMU, so we map it ourselves:
 * one 2MiB page hung off a fresh PDPT/PD pair in free low memory.
 */
#include "xhg.h"

/* ---- port I/O ---- */
static inline void outb(u16 p, u8 v){ asm volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline void outw(u16 p, u16 v){ asm volatile("outw %0,%1"::"a"(v),"Nd"(p)); }
static inline void outl(u16 p, u32 v){ asm volatile("outl %0,%1"::"a"(v),"Nd"(p)); }
static inline u8   inb(u16 p){ u8 v; asm volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline u16  inw(u16 p){ u16 v; asm volatile("inw %1,%0":"=a"(v):"Nd"(p)); return v; }
static inline u32  inl(u16 p){ u32 v; asm volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }

/* ---- serial (COM1) ---- */
#define COM1 0x3F8

static void serial_init(void)
{
    outb(COM1 + 1, 0x00);   /* no interrupts */
    outb(COM1 + 3, 0x80);   /* DLAB on */
    outb(COM1 + 0, 0x03);   /* divisor 3 -> 38400 baud */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03);   /* 8N1 */
    outb(COM1 + 2, 0xC7);   /* FIFO on, clear */
    outb(COM1 + 4, 0x0B);   /* RTS/DSR */
}

static void serial_putc(char c)
{
    while (!(inb(COM1 + 5) & 0x20))
        ;
    outb(COM1, (u8)c);
}

/* ---- Bochs dispi (QEMU std VGA) ---- */
#define DISPI_INDEX 0x1CE
#define DISPI_DATA  0x1CF
#define DISPI_XRES       0x01
#define DISPI_YRES       0x02
#define DISPI_BPP        0x03
#define DISPI_ENABLE     0x04
#define DISPI_VIRT_WIDTH 0x06

static void dispi_write(u16 idx, u16 val)
{
    outw(DISPI_INDEX, idx);
    outw(DISPI_DATA, val);
}

static u32 pci_read32(u8 bus, u8 dev, u8 fn, u8 off)
{
    u32 addr = 0x80000000u | ((u32)bus << 16) | ((u32)dev << 11)
             | ((u32)fn << 8) | (off & 0xFC);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

/* ---- framebuffer text console ---- */
#define FB_W 1024
#define FB_H 768
#define CELL 16          /* 8x8 font drawn at 2x */
#define COLS (FB_W / CELL)
#define ROWS (FB_H / CELL)

static volatile u32 *fb;
static int cur_row, cur_col;
static u32 fg = 0xFFE0E0E0;   /* near-white */
static u32 bg = 0xFF000000;   /* black */

static void fb_pixel(int x, int y, u32 c)
{
    fb[(u64)y * FB_W + x] = c;
}

static void fb_clear_row(int row)
{
    for (int y = row * CELL; y < (row + 1) * CELL; y++)
        for (int x = 0; x < FB_W; x++)
            fb[(u64)y * FB_W + x] = bg;
}

static void fb_putcell(int row, int col, char c)
{
    const volatile u8 *glyph = (const volatile u8 *)0x5000 + (u8)c * 8;
    for (int gy = 0; gy < 8; gy++) {
        u8 bits = glyph[gy];
        for (int gx = 0; gx < 8; gx++) {
            u32 color = (bits & (0x80 >> gx)) ? fg : bg;
            for (int sy = 0; sy < 2; sy++)
                for (int sx = 0; sx < 2; sx++)
                    fb_pixel(col * CELL + gx * 2 + sx,
                             row * CELL + gy * 2 + sy, color);
        }
    }
}

static void fb_scroll_up(void)
{
    for (int y = 0; y < (ROWS - 1) * CELL; y++)
        for (int x = 0; x < FB_W; x++)
            fb[(u64)y * FB_W + x] = fb[(u64)(y + CELL) * FB_W + x];
    fb_clear_row(ROWS - 1);
}

/* Map the framebuffer into the stage2 page tables. QEMU's VGA LFB
 * (0xF0000000) lives inside the PML4[0] 512GB window, so we hang a fresh
 * PD off the existing PDPT@0x2000 — never touch PML4[0] itself, that
 * would tear down the identity map the kernel is running on. */
static void fb_map(u32 fb_phys)
{
    volatile u64 *pdpt = (volatile u64 *)0x2000UL;
    volatile u64 *pd   = (volatile u64 *)0x7000UL;
    u64 i3 = (fb_phys >> 30) & 511;
    u64 i2 = (fb_phys >> 21) & 511;
    u64 base2m = fb_phys & ~0x1FFFFULL;
    /* The 1024x768x32 surface is 3 MiB — one 2MiB page is NOT enough
     * (writes past y=512 faulted). Map every 2MiB page the surface
     * can touch, starting from the containing page. */
    u64 off    = fb_phys - base2m;
    u64 span   = off + (u64)FB_W * FB_H * 4;
    int npages = (int)((span + 0x1FFFFFULL) >> 21);

    for (int i = 0; i < 512; i++)
        pd[i] = 0;
    /* P|W|U — the U/S bit is required at EVERY walk level: with the
     * PDPT entry supervisor-only, ring-3 stores still faulted even
     * with the leaf PDE user-accessible (V0.13 lesson). */
    pdpt[i3] = (u64)0x7000 | 0x07;      /* present | write | user */
    for (int n = 0; n < npages && i2 + n < 512; n++)
        pd[i2 + n] = (base2m + ((u64)n << 21)) | 0x87;  /* P|W|U|2MiB */

    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    asm volatile("mov %0, %%cr3" :: "r"(cr3));
}

void console_init(void)
{
    serial_init();

    /* Light the display: 1024x768x32 via Bochs dispi. */
    dispi_write(DISPI_ENABLE, 0x0000);
    dispi_write(DISPI_XRES, FB_W);
    dispi_write(DISPI_YRES, FB_H);
    dispi_write(DISPI_BPP, 32);
    dispi_write(DISPI_VIRT_WIDTH, FB_W);
    dispi_write(DISPI_ENABLE, 0x0001 | 0x0040);   /* enabled + linear fb */

    /* Framebuffer physical address: PCI BAR0 of the VGA device (00:02.0). */
    u32 bar = pci_read32(0, 2, 0, 0x10) & 0xFFFFFFF0u;
    if (bar == 0 || bar == 0xFFFFFFF0u)
        bar = 0xF0000000u;                        /* QEMU std VGA default */
    fb_map(bar);
    fb = (volatile u32 *)(u64)bar;

    for (int r = 0; r < ROWS; r++)
        fb_clear_row(r);
    cur_row = 0;
    cur_col = 0;
}

void console_putc(char c)
{
    serial_putc(c);                     /* serial always mirrors */

    if (!fb)
        return;
    if (c == '\n') {
        cur_col = 0;
        cur_row++;
    } else if (c == '\b') {
        if (cur_col > 0) {
            cur_col--;
            fb_putcell(cur_row, cur_col, ' ');
        }
    } else if (c >= ' ' && c <= '~') {
        fb_putcell(cur_row, cur_col, c);
        cur_col++;
        if (cur_col >= COLS) {
            cur_col = 0;
            cur_row++;
        }
    }
    if (cur_row >= ROWS) {
        fb_scroll_up();
        cur_row = ROWS - 1;
    }
}

void console_puts(const char *s)
{
    while (*s)
        console_putc(*s++);
}

u64 console_write(const char *s, u64 len)
{
    if (!s || len == 0)
        return 0;
    for (u64 i = 0; i < len; i++)
        console_putc(s[i]);
    return len;
}

void console_clear(void)
{
    for (int r = 0; r < ROWS; r++)
        fb_clear_row(r);
    cur_row = 0;
    cur_col = 0;
}

void console_puthex(u64 v)
{
    static const char hexd[] = "0123456789abcdef";
    char buf[19];
    int i = 0;
    buf[i++] = '0';
    buf[i++] = 'x';
    int started = 0;
    for (int s = 60; s >= 0; s -= 4) {
        u8 d = (u8)((v >> s) & 0xF);
        if (d || started || s == 0) {
            buf[i++] = hexd[d];
            started = 1;
        }
    }
    buf[i] = 0;
    console_puts(buf);
}

/* V0.13: expose the fb geometry + physical address to ring 3. The
 * fb variable itself is a kernel virtual == physical identity value,
 * so handing out the physical address is enough for userland to
 * build its own pointer. */
void console_fb_info(u64 out[4])
{
    out[0] = FB_W;
    out[1] = FB_H;
    out[2] = FB_W * 4;                  /* pitch in bytes (32bpp) */
    out[3] = (u64)(unsigned long)fb;
}
