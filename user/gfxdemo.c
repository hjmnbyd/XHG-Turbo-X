/* XHG Turbo X V0.18 — gfxdemo: keyboard + mouse window manager seed
 * (lingguang rewrite).
 *
 * V0.18 adds title-bar dragging: pressing the left button hit-tests
 * the window title bars topmost-first; a hit focuses/raises that
 * window and grabs it (cursor offset remembered), motion while held
 * moves the window (clamped to the desktop above the taskbar), and
 * release drops it. The V0.16/V0.17 manager stays — TAB cycles
 * focus, W/A/S/D moves the focused window in 16 px steps, Q quits
 * with code 42, crosshair cursor paints on top (red while the left
 * button is held). Every event triggers a full-scene redraw — the
 * "dirty rectangle" optimization is left for a later version.
 */
#include "gfx.h"

static u32 bg_px(int x, int y)
{
    /* deterministic two-channel gradient: red across, green down */
    return (u32)(((u64)x * 255 / (GFX_W - 1)) << 16
               | ((u64)y * 255 / (GFX_H - 1)) << 8);
}

#define NW 3
#define FOCUS_C 0xFFD600

/* initial layout; wins[] is the live, movable copy */
static const gfx_win_t WIN_INIT[NW] = {
    {  70, 140, 380, 240, "TERMINAL",   0x0D47A1, 0x1E88E5, 0x101418, 0xFFFFFF },
    { 420, 330, 320, 200, "HEX MONITOR",0x00695C, 0x00897F, 0x0F1F1C, 0x80CBC4 },
    { 700, 140, 260, 220, "NOTES",      0x6A1B9A, 0x8E24AA, 0x1A1026, 0xE1BEE7 },
};
static gfx_win_t wins[NW];
static int focus;

/* V0.17 cursor state */
static i64 mx = 512, my = 384;
static i64 mbtn;

/* V0.18 drag state: -1 = idle, else index of the grabbed window;
 * grab_* remembers where inside the window the cursor pressed */
static int drag = -1;
static i64 grab_dx, grab_dy;

/* topmost-first title-bar hit test; -1 when the press lands nowhere.
 * The focused window is drawn last (= on top), so probe it first. */
static int tb_hit(i64 px, i64 py)
{
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < NW; i++) {
            if ((pass == 0) != (i == focus))
                continue;
            const gfx_win_t *w = &wins[i];
            if (px >= w->x && px < w->x + w->w
             && py >= w->y && py < w->y + WIN_TB)
                return i;
        }
    }
    return -1;
}

static void clamp_win(gfx_win_t *w)
{
    if (w->x < 0) w->x = 0;
    if (w->y < 0) w->y = 0;
    if (w->x + w->w > (i64)GFX_W)  w->x = (i64)GFX_W - w->w;
    if (w->y + w->h > 744)         w->y = 744 - w->h;
}

static void draw_taskbar(void)
{
    fill_rect(0, 744, 1024, 24, 0x222222);
    hline(0, 1023, 744, 0x000000);
    fill_rect(8, 748, 56, 16, 0x1E88E5);
    draw_text(14, 752, "START", 0xFFFFFF, 1);
}

static void draw_window(int i)
{
    gfx_win_t *w = &wins[i];
    gfx_win_t chrome = *w;
    if (i == focus)
        chrome.border = FOCUS_C;
    win_draw(&chrome);

    switch (i) {
    case 0:
        draw_text(w->x + 14, w->y + 32, "XHG TURBO X WINDOW MANAGER", 0x00E5FF, 1);
        draw_text(w->x + 14, w->y + 48, "TAB CYCLES FOCUS", 0x9E9E9E, 1);
        draw_text(w->x + 14, w->y + 64, "W/A/S/D MOVES THE FOCUSED ONE", 0x9E9E9E, 1);
        break;
    case 1:
        draw_text(w->x + 14, w->y + 32, "0040  48 65 6C 6C 6F 00", 0x80CBC4, 1);
        draw_text(w->x + 14, w->y + 46, "0048  58 48 47 20 54 55", 0x80CBC4, 1);
        draw_text(w->x + 14, w->y + 60, "FOCUS RAISES ME ON TOP", 0xFFFFFF, 1);
        break;
    case 2:
        draw_text(w->x + 14, w->y + 32, "FOCUSED WINDOW", 0xE1BEE7, 1);
        draw_text(w->x + 14, w->y + 46, "GETS A YELLOW BORDER", 0xE1BEE7, 1);
        draw_text(w->x + 14, w->y + 60, "AND RAISES ON TOP", 0x9E9E9E, 1);
        break;
    }
    win_end();
}

static void draw_cursor(void)
{
    u32 c = (mbtn & 1) ? 0xFF5252 : 0x00E5FF;
    hline(mx - 4, mx + 4, my, c);
    for (i64 yy = my - 4; yy <= my + 4; yy++)
        put_px(mx, yy, c);
}

static void draw_all(void)
{
    for (int y = 0; y < (i64)GFX_H; y++)
        for (int x = 0; x < (i64)GFX_W; x++)
            put_px(x, y, bg_px(x, y));

    draw_text(64, 48, "XHG TURBO X V0.18", 0xFFFFFF, 3);
    hline(64, 64 + text_w(17, 3), 78, 0xFFFFFF);
    draw_text(64, 100, "TAB FOCUS   W/A/S/D MOVE   DRAG TITLE   Q QUIT", 0xFFFFFF, 1);
    draw_taskbar();

    /* unfocused first, focused last: focus raises on top */
    for (int i = 0; i < NW; i++)
        if (i != focus)
            draw_window(i);
    draw_window(focus);

    draw_cursor();
}

void _start(long argc, char **argv)
{
    (void)argc; (void)argv;

    if (gfx_init() != 0)
        gfx_exit_bad();

    for (int i = 0; i < NW; i++)
        wins[i] = WIN_INIT[i];

    draw_all();

    for (;;) {
        i64 k = gfx_getkey();
        i64 dx, dy, nb;
        i64 mev = gfx_getmouse(&dx, &dy, &nb);
        if (k < 0 && !mev) {
            gfx_yield();
            continue;
        }
        int moved = 0;
        gfx_win_t *w = &wins[focus];
        switch (k) {
        case '\t': focus = (focus + 1) % NW; moved = 1; break;
        case 'w':  w->y -= 16; moved = 1; break;
        case 's':  w->y += 16; moved = 1; break;
        case 'a':  w->x -= 16; moved = 1; break;
        case 'd':  w->x += 16; moved = 1; break;
        case 'q':  gfx_exit_ok(42); break;
        default:   break;
        }
        if (mev) {
            mbtn = nb;
            mx += dx; my += dy;
            if (mx < 0) mx = 0;
            if (my < 0) my = 0;
            if (mx > (i64)GFX_W - 1)  mx = (i64)GFX_W - 1;
            if (my > (i64)GFX_H - 1)  my = (i64)GFX_H - 1;
            /* V0.18 drag state machine */
            if (mbtn & 1) {
                if (drag < 0) {              /* press: grab a title bar */
                    int hit = tb_hit(mx, my);
                    if (hit >= 0) {
                        focus = hit;         /* grabbed window raises */
                        drag = hit;
                        grab_dx = mx - wins[hit].x;
                        grab_dy = my - wins[hit].y;
                    }
                } else {                     /* held: follow the cursor */
                    wins[drag].x = mx - grab_dx;
                    wins[drag].y = my - grab_dy;
                    clamp_win(&wins[drag]);
                }
            } else {
                drag = -1;                   /* release: drop it */
            }
            moved = 1;
        }
        if (moved) {
            if (k >= 0 && k != 'q')
                clamp_win(w);
            draw_all();
        }
    }
}
