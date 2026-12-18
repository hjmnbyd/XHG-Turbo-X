/* XHG Turbo X V0.14 — userland graphics library, single header
 * (lingguang rewrite).
 *
 * Ring-3 draws straight into the framebuffer: the kernel maps the
 * VGA linear fb with the user bit (V0.13) and FBINFO=27 hands out
 * {w, h, pitch, phys-addr}. This header wraps the primitives
 * (pixels, rects, lines, circles) plus a full printable-ASCII 5x7
 * bitmap font (column-major, LSB = top row, classic glyph set) and
 * a scaled text renderer. Freestanding: no libc, kernel syscalls
 * only.
 *
 *   1 = EXIT(code)   2 = WRITE(buf, len)   5 = TICKS()
 *   27 = FBINFO(out[4])
 */
#ifndef XHG_GFX_H
#define XHG_GFX_H

typedef unsigned long u64;
typedef long i64;
typedef unsigned int u32;
typedef unsigned short u16;
typedef short i16;
typedef unsigned char u8;

#define XHG_SYS_WRITE  2
#define XHG_SYS_TICKS  5
#define XHG_SYS_EXIT   1
#define XHG_SYS_YIELD  4
#define XHG_SYS_FBINFO 27
#define XHG_SYS_GETKEY 28
#define XHG_SYS_GETMOUSE 29

static i64 gfx_sc3(u64 nr, u64 a1, u64 a2)
{
    i64 ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2) : "memory");
    return ret;
}

static u64 gfx_ticks(void) { return (u64)gfx_sc3(XHG_SYS_TICKS, 0, 0); }

/* V0.16: non-blocking key read (-1 when empty) + idle yield that
 * wakes on the next interrupt (keyboard included) */
static i64 gfx_getkey(void) { return gfx_sc3(XHG_SYS_GETKEY, 0, 0); }
static void gfx_yield(void) { gfx_sc3(XHG_SYS_YIELD, 0, 0); }

/* V0.17: mouse poll. Fills *dx/*dy (signed, screen coords: +x right,
 * +y down) and *btn (bit0 left, bit1 right, bit2 middle); returns 1
 * when the mouse sent anything (movement or button change) since the
 * last poll, 0 when nothing happened. */
static i64 gfx_getmouse(i64 *dx, i64 *dy, i64 *btn)
{
    u64 ev = (u64)gfx_sc3(XHG_SYS_GETMOUSE, 0, 0);
    u64 raw_dx = (ev >> 8) & 0xFFFF;
    u64 raw_dy = (ev >> 24) & 0xFFFF;
    *dx = (i64)(i16)(u16)raw_dx;
    *dy = (i64)(i16)(u16)raw_dy;
    *btn = (i64)(ev & 0x07);
    return (i64)((ev >> 7) & 1);
}

/* ---- framebuffer state; colors are 0xRRGGBB, fb is XRGB32 LE ---- */
static u64 GFX_W, GFX_H, GFX_PITCH;
static volatile u32 *gfx_fb;

/* returns 0 on success, nonzero if the fb is missing or unexpected */
static int gfx_init(void)
{
    u64 info[4];
    gfx_sc3(XHG_SYS_FBINFO, (u64)info, 0);
    GFX_W = info[0]; GFX_H = info[1]; GFX_PITCH = info[2];
    gfx_fb = (volatile u32 *)info[3];
    if (!gfx_fb || GFX_W != 1024 || GFX_H != 768)
        return -1;
    return 0;
}

static void gfx_exit_ok(int code)
{
    static const char ok[] = "gfx: 1024x768 userland draw ok\n";
    gfx_sc3(XHG_SYS_WRITE, (u64)ok, sizeof(ok) - 1);
    asm volatile("int $0x80" :: "a"(XHG_SYS_EXIT), "D"((u64)code));
    for (;;) asm volatile("hlt");
}

static void gfx_exit_bad(void)
{
    static const char msg[] = "gfx: bad fbinfo\n";
    gfx_sc3(XHG_SYS_WRITE, (u64)msg, sizeof(msg) - 1);
    asm volatile("int $0x80" :: "a"(XHG_SYS_EXIT), "D"(1UL));
    for (;;) asm volatile("hlt");
}

/* ---- V0.15: clip region (half-open rect). When CL_ON, put_px
 * drops everything outside; window content draws through it. ---- */
static int CL_ON, CL_X0, CL_Y0, CL_X1, CL_Y1;

/* ---- V0.22: clip lock. While locked, clip_off is a no-op and
 * clip_set intersects with the locked rect, so an outer damage clip
 * survives win_draw's internal clip management. ---- */
static int CL_LOCK, CL_LX0, CL_LY0, CL_LX1, CL_LY1;

/* ---- V0.22: framebuffer write counter, for redraw-cost stats. ---- */
static long PX_COUNT;

static void px_count_reset(void) { PX_COUNT = 0; }
static long px_count_get(void) { return PX_COUNT; }

static void clip_off(void) { if (!CL_LOCK) CL_ON = 0; }

static void clip_set(int x0, int y0, int x1, int y1)
{
    if (CL_LOCK) {   /* intersect with the locked damage rect */
        if (x0 < CL_LX0) x0 = CL_LX0;
        if (y0 < CL_LY0) y0 = CL_LY0;
        if (x1 > CL_LX1) x1 = CL_LX1;
        if (y1 > CL_LY1) y1 = CL_LY1;
    }
    CL_ON = 1;
    CL_X0 = x0; CL_Y0 = y0; CL_X1 = x1; CL_Y1 = y1;
    if (CL_X0 < 0) CL_X0 = 0;
    if (CL_Y0 < 0) CL_Y0 = 0;
    if (CL_X1 > (i64)GFX_W) CL_X1 = (i64)GFX_W;
    if (CL_Y1 > (i64)GFX_H) CL_Y1 = (i64)GFX_H;
}

static void clip_lock_set(int x0, int y0, int x1, int y1)
{
    CL_LOCK = 0;
    clip_set(x0, y0, x1, y1);
    CL_LX0 = CL_X0; CL_LY0 = CL_Y0; CL_LX1 = CL_X1; CL_LY1 = CL_Y1;
    CL_LOCK = 1;
}

static void clip_lock_off(void)
{
    CL_LOCK = 0;
    CL_ON = 0;
}

static void put_px(int x, int y, u32 c)
{
    if (x < 0 || y < 0 || x >= (i64)GFX_W || y >= (i64)GFX_H)
        return;
    if (CL_ON && (x < CL_X0 || x >= CL_X1 || y < CL_Y0 || y >= CL_Y1))
        return;
    PX_COUNT++;
    *(u32 *)((u8 *)gfx_fb + (u64)y * GFX_PITCH + (u64)x * 4) = c;
}

static void hline(int x0, int x1, int y, u32 c)
{
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    for (int x = x0; x <= x1; x++) put_px(x, y, c);
}

static void vline(int x, int y0, int y1, u32 c)
{
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    for (int y = y0; y <= y1; y++) put_px(x, y, c);
}

static void fill_rect(int x0, int y0, int w, int h, u32 c)
{
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            put_px(x, y, c);
}

static void draw_rect(int x0, int y0, int w, int h, u32 c)
{
    hline(x0, x0 + w - 1, y0, c);
    hline(x0, x0 + w - 1, y0 + h - 1, c);
    vline(x0, y0, y0 + h - 1, c);
    vline(x0 + w - 1, y0, y0 + h - 1, c);
}

/* Bresenham, all octants */
static void draw_line(int x0, int y0, int x1, int y1, u32 c)
{
    int dx = x1 - x0, dy = y1 - y0;
    int sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int err = dx - dy;
    for (;;) {
        put_px(x0, y0, c);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

static void draw_circle(int cx, int cy, int r, u32 c)
{
    for (int x = -r; x <= r; x++)
        for (int y = -r; y <= r; y++) {
            int d = x * x + y * y;
            if (d <= r * r && d > (r - 2) * (r - 2))
                put_px(cx + x, cy + y, c);
        }
}

static void fill_circle(int cx, int cy, int r, u32 c)
{
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r)
                put_px(cx + x, cy + y, c);
}

/* ---- 5x7 bitmap font, column-major: one byte per column, LSB =
 * top row, 5 columns x 7 rows + 1 blank spacing column. Covers
 * printable ASCII 0x20..0x7E (classic public-domain glyph set). ---- */
static const u8 font5x7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00}, /* ' ' */
    {0x00,0x00,0x5F,0x00,0x00}, /* ! */
    {0x00,0x07,0x00,0x07,0x00}, /* " */
    {0x14,0x7F,0x14,0x7F,0x14}, /* # */
    {0x24,0x2A,0x7F,0x2A,0x12}, /* $ */
    {0x23,0x13,0x08,0x64,0x62}, /* % */
    {0x36,0x49,0x55,0x22,0x50}, /* & */
    {0x00,0x05,0x03,0x00,0x00}, /* ' */
    {0x00,0x1C,0x22,0x41,0x00}, /* ( */
    {0x00,0x41,0x22,0x1C,0x00}, /* ) */
    {0x14,0x08,0x3E,0x08,0x14}, /* * */
    {0x08,0x08,0x3E,0x08,0x08}, /* + */
    {0x00,0x50,0x30,0x00,0x00}, /* , */
    {0x08,0x08,0x08,0x08,0x08}, /* - */
    {0x00,0x60,0x60,0x00,0x00}, /* . */
    {0x20,0x10,0x08,0x04,0x02}, /* / */
    {0x3E,0x51,0x49,0x45,0x3E}, /* 0 */
    {0x00,0x42,0x7F,0x40,0x00}, /* 1 */
    {0x42,0x61,0x51,0x49,0x46}, /* 2 */
    {0x21,0x41,0x45,0x4B,0x31}, /* 3 */
    {0x18,0x14,0x12,0x7F,0x10}, /* 4 */
    {0x27,0x45,0x45,0x45,0x39}, /* 5 */
    {0x3C,0x4A,0x49,0x49,0x30}, /* 6 */
    {0x01,0x71,0x09,0x05,0x03}, /* 7 */
    {0x36,0x49,0x49,0x49,0x36}, /* 8 */
    {0x06,0x49,0x49,0x29,0x1E}, /* 9 */
    {0x00,0x36,0x36,0x00,0x00}, /* : */
    {0x00,0x56,0x36,0x00,0x00}, /* ; */
    {0x00,0x08,0x14,0x22,0x41}, /* < */
    {0x14,0x14,0x14,0x14,0x14}, /* = */
    {0x41,0x22,0x14,0x08,0x00}, /* > */
    {0x02,0x01,0x51,0x09,0x06}, /* ? */
    {0x32,0x49,0x79,0x41,0x3E}, /* @ */
    {0x7E,0x11,0x11,0x11,0x7E}, /* A */
    {0x7F,0x49,0x49,0x49,0x36}, /* B */
    {0x3E,0x41,0x41,0x41,0x22}, /* C */
    {0x7F,0x41,0x41,0x22,0x1C}, /* D */
    {0x7F,0x49,0x49,0x49,0x41}, /* E */
    {0x7F,0x09,0x09,0x09,0x01}, /* F */
    {0x3E,0x41,0x49,0x49,0x7A}, /* G */
    {0x7F,0x08,0x08,0x08,0x7F}, /* H */
    {0x00,0x41,0x7F,0x41,0x00}, /* I */
    {0x20,0x40,0x41,0x3F,0x01}, /* J */
    {0x7F,0x08,0x14,0x22,0x41}, /* K */
    {0x7F,0x40,0x40,0x40,0x40}, /* L */
    {0x7F,0x02,0x0C,0x02,0x7F}, /* M */
    {0x7F,0x04,0x08,0x10,0x7F}, /* N */
    {0x3E,0x41,0x41,0x41,0x3E}, /* O */
    {0x7F,0x09,0x09,0x09,0x06}, /* P */
    {0x3E,0x41,0x51,0x21,0x5E}, /* Q */
    {0x7F,0x09,0x19,0x29,0x46}, /* R */
    {0x46,0x49,0x49,0x49,0x31}, /* S */
    {0x01,0x01,0x7F,0x01,0x01}, /* T */
    {0x3F,0x40,0x40,0x40,0x3F}, /* U */
    {0x1F,0x20,0x40,0x20,0x1F}, /* V */
    {0x3F,0x40,0x38,0x40,0x3F}, /* W */
    {0x63,0x14,0x08,0x14,0x63}, /* X */
    {0x07,0x08,0x70,0x08,0x07}, /* Y */
    {0x61,0x51,0x49,0x45,0x43}, /* Z */
    {0x00,0x7F,0x41,0x41,0x00}, /* [ */
    {0x02,0x04,0x08,0x10,0x20}, /* '\' */
    {0x00,0x41,0x41,0x7F,0x00}, /* ] */
    {0x04,0x02,0x01,0x02,0x04}, /* ^ */
    {0x40,0x40,0x40,0x40,0x40}, /* _ */
    {0x00,0x01,0x02,0x04,0x00}, /* ` */
    {0x20,0x54,0x54,0x54,0x78}, /* a */
    {0x7F,0x48,0x44,0x44,0x38}, /* b */
    {0x38,0x44,0x44,0x44,0x20}, /* c */
    {0x38,0x44,0x44,0x48,0x7F}, /* d */
    {0x38,0x54,0x54,0x54,0x18}, /* e */
    {0x08,0x7E,0x09,0x01,0x02}, /* f */
    {0x0C,0x52,0x52,0x52,0x3E}, /* g */
    {0x7F,0x08,0x04,0x04,0x78}, /* h */
    {0x00,0x44,0x7D,0x40,0x00}, /* i */
    {0x20,0x40,0x44,0x3D,0x00}, /* j */
    {0x7F,0x10,0x28,0x44,0x00}, /* k */
    {0x00,0x41,0x7F,0x40,0x00}, /* l */
    {0x7C,0x04,0x18,0x04,0x78}, /* m */
    {0x7C,0x08,0x04,0x04,0x78}, /* n */
    {0x38,0x44,0x44,0x44,0x38}, /* o */
    {0x7C,0x08,0x04,0x04,0x78}, /* p */
    {0x38,0x44,0x44,0x48,0x7C}, /* q */
    {0x7C,0x08,0x04,0x08,0x78}, /* r */
    {0x74,0x54,0x54,0x54,0x2C}, /* s */
    {0x08,0x08,0x3E,0x04,0x04}, /* t */
    {0x3C,0x40,0x40,0x20,0x7C}, /* u */
    {0x1C,0x20,0x40,0x20,0x1C}, /* v */
    {0x3C,0x40,0x30,0x40,0x3C}, /* w */
    {0x44,0x28,0x10,0x28,0x44}, /* x */
    {0x0C,0x50,0x50,0x50,0x3C}, /* y */
    {0x44,0x64,0x54,0x4C,0x44}, /* z */
    {0x00,0x08,0x36,0x41,0x00}, /* { */
    {0x00,0x00,0x7F,0x00,0x00}, /* | */
    {0x00,0x41,0x36,0x08,0x00}, /* } */
    {0x08,0x04,0x08,0x10,0x08}, /* ~ */
};

#define FONT_W 5
#define FONT_H 7
#define FONT_ADV 6   /* cell advance: 5 glyph cols + 1 spacing */

static void draw_char(int x0, int y0, char ch, u32 c, int scale)
{
    if (ch < 0x20 || ch > 0x7E)
        ch = '?';
    const u8 *g = font5x7[ch - 0x20];
    for (int col = 0; col < FONT_W; col++)
        for (int row = 0; row < FONT_H; row++)
            if ((g[col] >> row) & 1)
                fill_rect(x0 + col * scale, y0 + row * scale,
                          scale, scale, c);
}

static void draw_text(int x0, int y0, const char *s, u32 c, int scale)
{
    int x = x0;
    for (; *s; s++) {
        draw_char(x, y0, *s, c, scale);
        x += FONT_ADV * scale;
    }
}

static int text_w(int n, int scale) { return n * FONT_ADV * scale; }

/* ---- V0.15: window primitive. A window is a bordered body with a
 * title bar, close box and drop shadow; win_draw paints the chrome
 * and leaves the clip set to the client area, so subsequent draws
 * (text, shapes, animation) are clipped to the window. win_end
 * releases the clip. ---- */
#define WIN_TB 18   /* title bar height */

typedef struct {
    int x, y, w, h;      /* outer rect incl. 1px border */
    const char *title;
    u32 border, tbcol, bgcol, txtcol;
} gfx_win_t;

static void win_draw(const gfx_win_t *w)
{
    clip_set(0, 0, GFX_W, GFX_H);   /* full screen; under a V0.22 clip
    * lock this intersects back to the locked damage rect, so each
    * window starts from the outer clip, not the previous client */
    /* drop shadow, offset +5 */
    fill_rect(w->x + 5, w->y + 5, w->w, w->h, 0x1A1A1A);
    /* body + border */
    fill_rect(w->x, w->y, w->w, w->h, w->bgcol);
    draw_rect(w->x, w->y, w->w, w->h, w->border);
    /* title bar */
    fill_rect(w->x + 1, w->y + 1, w->w - 2, WIN_TB, w->tbcol);
    hline(w->x, w->x + w->w - 1, w->y + WIN_TB, w->border);
    /* close box with an X */
    int cb = w->x + w->w - WIN_TB;
    draw_rect(cb, w->y + 3, WIN_TB - 6, WIN_TB - 6, w->border);
    draw_line(cb + 3, w->y + 6, cb + WIN_TB - 9, w->y + WIN_TB - 3, w->border);
    draw_line(cb + WIN_TB - 9, w->y + 6, cb + 3, w->y + WIN_TB - 3, w->border);
    /* title text, vertically centered in the bar */
    draw_text(w->x + 8, w->y + (WIN_TB - FONT_H) / 2, w->title, w->txtcol, 1);
    /* content clip = client area (inside border, below title bar) */
    clip_set(w->x + 1, w->y + WIN_TB + 1, w->x + w->w - 1, w->y + w->h - 1);
}

static void win_end(void) { clip_off(); }

#endif /* XHG_GFX_H */
