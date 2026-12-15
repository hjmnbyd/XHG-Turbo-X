/* XHG Turbo X V0.14 — gfxdemo: font specimen on top of the new
 * userland gfx library (lingguang rewrite).
 *
 * V0.14 extracts the V0.13 drawing primitives into user/gfx.h and
 * upgrades the 9-glyph ad-hoc font to the full printable-ASCII 5x7
 * set (95 glyphs, column-major). The demo renders a specimen chart
 * at scales 1/2/3 plus the shape primitives, ends with a
 * deterministic static frame for the host screendump pixel check.
 */
#include "gfx.h"

static u32 bg_px(int x, int y)
{
    /* deterministic two-channel gradient: red across, green down */
    return (u32)(((u64)x * 255 / (GFX_W - 1)) << 16
               | ((u64)y * 255 / (GFX_H - 1)) << 8);
}

static void draw_scene(void)
{
    for (int y = 0; y < (i64)GFX_H; y++)
        for (int x = 0; x < (i64)GFX_W; x++)
            put_px(x, y, bg_px(x, y));

    /* title, scale 3 */
    draw_text(64, 48, "XHG TURBO X V0.14", 0xFFFFFF, 3);
    hline(64, 64 + text_w(17, 3), 78, 0xFFFFFF);

    /* pangram, scale 2 — uppercase */
    draw_text(64, 140, "THE QUICK BROWN FOX", 0x00E5FF, 2);
    draw_text(64, 172, "JUMPS OVER LAZY DOG", 0x00E5FF, 2);

    /* digits + symbols, scale 2 */
    draw_text(64, 230, "0123456789", 0xFFD600, 2);
    draw_text(64, 262, "!\"#$%&'()*+,-./:;<=>?@", 0xFFD600, 2);

    /* lowercase pangram, scale 2 */
    draw_text(64, 320, "the quick brown fox", 0x76FF03, 2);
    draw_text(64, 352, "jumps over lazy dog", 0x76FF03, 2);

    /* full printable ASCII, scale 1, two rows of 48 */
    draw_text(64, 430,
              " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNO", 0xFFFFFF, 1);
    draw_text(64, 446,
              "PQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~", 0xFFFFFF, 1);

    /* shape continuity from V0.13 */
    fill_circle(860, 180, 70, 0x0044CC);
    draw_circle(860, 400, 70, 0xFFFFFF);
    draw_line(0, 767, 511, 384, 0xFFFFFF);
    draw_line(1023, 767, 512, 384, 0x000000);
    draw_rect(780, 560, 160, 100, 0x00CC44);
    draw_text(800, 600, "GFX LIB", 0x00CC44, 2);
}

void _start(long argc, char **argv)
{
    (void)argc; (void)argv;

    if (gfx_init() != 0)
        gfx_exit_bad();

    /* short animation: cyan box bounces inside a band (~2 s) */
    int bx = 120, by = 620, vx = 3, vy = 2;
    u64 t0 = gfx_ticks();
    for (u64 tn = t0; tn - t0 < 200; tn = gfx_ticks()) {
        fill_rect(bx, by, 24, 24, bg_px(bx + 12, by + 12));
        bx += vx; by += vy;
        if (bx < 40 || bx > 900)  vx = -vx;
        if (by < 560 || by > 700) vy = -vy;
        fill_rect(bx, by, 24, 24, 0x00E5FF);
        u64 now;
        while ((now = gfx_ticks()) == tn)
            ;
        (void)now;
    }

    /* deterministic final frame for the host-side pixel check */
    draw_scene();

    gfx_exit_ok(42);
}
