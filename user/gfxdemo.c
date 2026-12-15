/* XHG Turbo X V0.13 — gfxdemo: ring-3 draws straight into the
 * framebuffer (lingguang rewrite).
 *
 * The kernel maps the VGA linear fb with the user bit (V0.13) and
 * FBINFO=27 hands out {w, h, pitch, phys-addr}. No kernel drawing
 * help beyond that: pixels, lines, circles, bars and a 5x7 bitmap
 * font are all done here, in userland. Ends with a deterministic
 * static frame so a host screendump can be pixel-checked.
 *
 *   2 = WRITE(buf, len)   1 = EXIT(code)
 *   5 = TICKS()           27 = FBINFO(out[4])
 */
typedef unsigned long u64;
typedef long i64;
typedef unsigned int u32;
typedef unsigned char u8;

#define XHG_SYS_WRITE  2
#define XHG_SYS_TICKS  5
#define XHG_SYS_EXIT   1
#define XHG_SYS_FBINFO 27

static i64 sc3(u64 nr, u64 a1, u64 a2)
{
    i64 ret;
    asm volatile("int $0x80" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2) : "memory");
    return ret;
}

static u64 ticks(void) { return (u64)sc3(XHG_SYS_TICKS, 0, 0); }
static void exit42(void)
{
    for (;;) asm volatile("hlt");
}

/* ---- colors are 0xRRGGBB; fb layout is XRGB32 little-endian ---- */
static u64 FB_W, FB_H, PITCH;
static volatile u32 *fb;

static void put_px(int x, int y, u32 c)
{
    if (x < 0 || y < 0 || x >= (i64)FB_W || y >= (i64)FB_H)
        return;
    *(u32 *)((u8 *)fb + (u64)y * PITCH + (u64)x * 4) = c;
}

static u32 bg_px(int x, int y)
{
    /* deterministic two-channel gradient: red across, green down */
    return (u32)(((u64)x * 255 / (FB_W - 1)) << 16
               | ((u64)y * 255 / (FB_H - 1)) << 8);
}

static void fill_rect(int x0, int y0, int w, int h, u32 c)
{
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            put_px(x, y, c);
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

/* ---- 5x7 bitmap font (bit 4 = leftmost pixel), scale 3 ---- */
struct glyph { char ch; u8 row[7]; };
static const struct glyph font[] = {
    { 'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11} },
    { 'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11} },
    { 'G', {0x0E,0x11,0x10,0x17,0x12,0x12,0x0D} },
    { 'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04} },
    { 'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E} },
    { 'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11} },
    { 'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E} },
    { 'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E} },
    { ' ', {0,0,0,0,0,0,0} },
};

static void draw_text(int x0, int y0, const char *s, u32 c, int scale)
{
    int x = x0;
    for (; *s; s++) {
        const struct glyph *g = 0;
        for (unsigned i = 0; i < sizeof(font) / sizeof(font[0]); i++)
            if (font[i].ch == *s) { g = &font[i]; break; }
        if (g) {
            for (int r = 0; r < 7; r++)
                for (int b = 0; b < 5; b++)
                    if ((g->row[r] >> (4 - b)) & 1)
                        fill_rect(x + b * scale, y0 + r * scale,
                                  scale, scale, c);
        }
        x += 6 * scale;
    }
}

/* ---- scene ---- */
static void draw_bars(void)
{
    static const u32 cols[8] = {
        0xFF0000, 0x00FF00, 0x0000FF, 0x00FFFF,
        0xFF00FF, 0xFFFF00, 0xFFFFFF, 0x808080
    };
    for (int i = 0; i < 8; i++)
        fill_rect(i * 128, 0, 128, 64, cols[i]);
}

static void draw_scene(void)
{
    for (int y = 0; y < (i64)FB_H; y++)
        for (int x = 0; x < (i64)FB_W; x++)
            put_px(x, y, bg_px(x, y));
    draw_bars();
    fill_circle(256, 400, 90, 0x0044CC);
    draw_circle(700, 400, 90, 0xFFFFFF);
    draw_line(0, 767, 511, 384, 0xFFFFFF);      /* white diagonal   */
    draw_line(1023, 767, 512, 384, 0x000000);   /* black diagonal   */
    fill_rect(470, 560, 84, 84, 0x00CC44);      /* green square     */
    for (int i = 0; i < 84; i += 12)            /* dashed border    */
        { put_px(470 + i, 560, 0); put_px(470 + i, 643, 0); }
    draw_text(300, 680, "XHG TURBO X", 0xFFFFFF, 3);
}

void _start(long argc, char **argv)
{
    (void)argc; (void)argv;

    u64 info[4];
    sc3(XHG_SYS_FBINFO, (u64)info, 0);
    FB_W = info[0]; FB_H = info[1]; PITCH = info[2];
    fb = (volatile u32 *)info[3];

    if (!fb || FB_W != 1024 || FB_H != 768) {
        static const char msg[] = "gfx: bad fbinfo\n";
        sc3(XHG_SYS_WRITE, (u64)msg, sizeof(msg) - 1);
        asm volatile("int $0x80" :: "a"(XHG_SYS_EXIT), "D"(1UL));
        exit42();
    }

    /* animation: cyan box bounces inside a band for ~2 s (200 ticks),
     * erased each frame by repainting the gradient under it */
    int bx = 120, by = 420, vx = 3, vy = 2;
    u64 t0 = ticks();
    for (u64 tn = t0; tn - t0 < 200; tn = ticks()) {
        fill_rect(bx, by, 24, 24, bg_px(bx + 12, by + 12));
        bx += vx; by += vy;
        if (bx < 40 || bx > 900)  vx = -vx;
        if (by < 400 || by > 560) vy = -vy;
        fill_rect(bx, by, 24, 24, 0x00E5FF);
        u64 now;
        while ((now = ticks()) == tn)
            ;
        (void)now;
    }

    /* deterministic final frame for the host-side pixel check */
    draw_scene();

    static const char ok[] = "gfx: 1024x768 userland draw ok\n";
    sc3(XHG_SYS_WRITE, (u64)ok, sizeof(ok) - 1);
    asm volatile("int $0x80" :: "a"(XHG_SYS_EXIT), "D"(42UL));
    exit42();
}
