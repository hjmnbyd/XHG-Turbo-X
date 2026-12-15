/* XHG Turbo X V0.15 — gfxdemo: window primitives on top of the gfx
 * library (lingguang rewrite).
 *
 * V0.15 adds a clip region and a window primitive to user/gfx.h:
 * win_draw paints chrome (drop shadow, border, title bar, close box)
 * and leaves the clip on the client area, so all content draws are
 * clipped. The demo builds a small desktop: taskbar, three static
 * windows (z-order overlap, client-edge text clipping, one running
 * off the right screen edge) plus a bounce window whose ball is
 * clipped by the client area during a ~2 s animation, then frozen
 * at a deterministic spot for the host screendump pixel check.
 */
#include "gfx.h"

static u32 bg_px(int x, int y)
{
    /* deterministic two-channel gradient: red across, green down */
    return (u32)(((u64)x * 255 / (GFX_W - 1)) << 16
               | ((u64)y * 255 / (GFX_H - 1)) << 8);
}

/* windows: A drawn first, B overlaps A (z-order), C runs off the
 * right screen edge, D hosts the clipped bounce animation */
static const gfx_win_t WIN_A = {  70, 120, 420, 280, "TERMINAL",
    0x0D47A1, 0x1E88E5, 0x101418, 0xFFFFFF };
static const gfx_win_t WIN_B = { 420, 300, 340, 220, "HEX MONITOR",
    0x00695C, 0x00897F, 0x0F1F1C, 0x80CBC4 };
static const gfx_win_t WIN_C = { 880,  80, 260, 300, "NOTES",
    0x6A1B9A, 0x8E24AA, 0x1A1026, 0xE1BEE7 };
static const gfx_win_t WIN_D = { 560, 560, 360, 180, "BOUNCE",
    0xE65100, 0xF57C00, 0x1A120C, 0xFFE0B2 };

#define BALL_R 12
#define BALL_C 0x00E5FF

static void draw_taskbar(void)
{
    fill_rect(0, 744, 1024, 24, 0x222222);
    hline(0, 1023, 744, 0x000000);
    fill_rect(8, 748, 56, 16, 0x1E88E5);
    draw_text(14, 752, "START", 0xFFFFFF, 1);
}

static void draw_desktop(void)
{
    for (int y = 0; y < (i64)GFX_H; y++)
        for (int x = 0; x < (i64)GFX_W; x++)
            put_px(x, y, bg_px(x, y));

    draw_text(64, 48, "XHG TURBO X V0.15", 0xFFFFFF, 3);
    hline(64, 64 + text_w(17, 3), 78, 0xFFFFFF);
    draw_taskbar();

    /* window A: overflow line proves client-edge clipping (kept below
     * the kernel console rows the exit messages will land on) */
    win_draw(&WIN_A);
    draw_text(84, 152, "XHG TURBO X WINDOW LAYER", 0x00E5FF, 1);
    draw_text(84, 168, "CLIENT AREA CLIP IS ACTIVE:", 0x9E9E9E, 1);
    draw_text(84, 240, "THIS LINE OVERFLOWS THE CLIENT EDGE 0123456789",
              0xFFD600, 2);
    draw_text(84, 280, "CLIPPED AT THE RIGHT BORDER, NOT THE SCREEN",
              0x9E9E9E, 1);
    win_end();

    /* window B: drawn after A, sits on top in the overlap */
    win_draw(&WIN_B);
    draw_text(432, 330, "0040  48 65 6C 6C 6F 00", 0x80CBC4, 1);
    draw_text(432, 344, "0048  58 48 47 20 54 55", 0x80CBC4, 1);
    draw_text(432, 358, "Z-ORDER: B OVER A", 0xFFFFFF, 1);
    win_end();

    /* window C: extends past the right screen edge; clip_set clamps
     * the client clip to the screen, nothing wraps or faults */
    win_draw(&WIN_C);
    draw_text(892, 110, "THIS WINDOW RUNS OFF THE SCREEN EDGE",
              0xE1BEE7, 1);
    draw_text(892, 130, "CLIENT CLAMPED TO 1024", 0x9E9E9E, 1);
    win_end();
}

static void bounce_anim(void)
{
    int bx = WIN_D.x + 60, by = WIN_D.y + 60;
    int vx = 3, vy = 2;
    int x0 = WIN_D.x + 1 + BALL_R, x1 = WIN_D.x + WIN_D.w - 2 - BALL_R;
    int y0 = WIN_D.y + WIN_TB + 1 + BALL_R, y1 = WIN_D.y + WIN_D.h - 2 - BALL_R;

    win_draw(&WIN_D);
    draw_text(WIN_D.x + 12, WIN_D.y + WIN_TB + 8, "BALL IS CLIPPED BY CLIENT",
              0x9E9E9E, 1);
    u64 t0 = gfx_ticks();
    for (u64 tn = t0; tn - t0 < 200; tn = gfx_ticks()) {
        fill_circle(bx, by, BALL_R, WIN_D.bgcol);   /* erase */
        bx += vx; by += vy;
        if (bx < x0 || bx > x1) vx = -vx;
        if (by < y0 || by > y1) vy = -vy;
        fill_circle(bx, by, BALL_R, BALL_C);
        u64 now;
        while ((now = gfx_ticks()) == tn)
            ;
        (void)now;
    }
    win_end();
}

void _start(long argc, char **argv)
{
    (void)argc; (void)argv;

    if (gfx_init() != 0)
        gfx_exit_bad();

    /* short animation: ball bounces inside window D's client area */
    bounce_anim();

    /* deterministic final frame for the host-side pixel check */
    draw_desktop();
    win_draw(&WIN_D);
    draw_text(WIN_D.x + 12, WIN_D.y + WIN_TB + 8, "BALL IS CLIPPED BY CLIENT",
              0x9E9E9E, 1);
    fill_circle(740, 660, BALL_R, BALL_C);   /* frozen ball */
    win_end();

    gfx_exit_ok(42);
}
