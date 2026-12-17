/* XHG Turbo X V0.20 — gfxdemo: keyboard + mouse window manager seed
 * (lingguang rewrite).
 *
 * V0.20 adds maximize/restore: pressing M toggles the focused window
 * between its own rect and the full desktop (0,0,1024,744); the old
 * rect is saved per slot and restored on the second press. Maximized
 * windows ignore WASD moves and title-bar dragging (grab still
 * focuses), and their close box sits at the top-right of the full
 * desktop. The V0.19 machinery stays — dynamic window set (close box
 * removes, N spawns with cascade/palette/auto-focus, alive-slot
 * table, TAB cycles live slots), V0.18 title-bar dragging, W/A/S/D
 * 16 px moves, Q quits with code 42, crosshair cursor red while the
 * left button is held, full-scene redraw per event.
 */
#include "gfx.h"

static u32 bg_px(int x, int y)
{
    /* deterministic two-channel gradient: red across, green down */
    return (u32)(((u64)x * 255 / (GFX_W - 1)) << 16
               | ((u64)y * 255 / (GFX_H - 1)) << 8);
}

#define MAXW 6
#define FOCUS_C 0xFFD600

/* initial layout; wins[] is the live, mutable slot table */
static const gfx_win_t WIN_INIT[3] = {
    {  70, 140, 380, 240, "TERMINAL",   0x0D47A1, 0x1E88E5, 0x101418, 0xFFFFFF },
    { 420, 330, 320, 200, "HEX MONITOR",0x00695C, 0x00897F, 0x0F1F1C, 0x80CBC4 },
    { 700, 140, 260, 220, "NOTES",      0x6A1B9A, 0x8E24AA, 0x1A1026, 0xE1BEE7 },
};
static gfx_win_t wins[MAXW];
static int alive[MAXW] = { 1, 1, 1, 0, 0, 0 };
static int nwin = 3, focus, spawn_count;
static int kinds[MAXW] = { 0, 1, 2 };   /* content style per slot */
static char titles[MAXW][12];           /* backing store for spawned titles */

/* V0.17 cursor state */
static i64 mx = 512, my = 384;
static i64 mbtn;

/* V0.18 drag state: -1 = idle, else index of the grabbed window */
static int drag = -1;
static i64 grab_dx, grab_dy;

/* V0.20 maximize state: per-slot flag + saved rect (x,y,w,h) */
static int maxed[MAXW];
static i64 savedr[MAXW][4];

static void set_title(int i, int num)
{
    char *t = titles[i];
    t[0]='W'; t[1]='I'; t[2]='N'; t[3]='D'; t[4]='O'; t[5]='W'; t[6]=' ';
    int a = num / 10, b = num % 10;
    if (a) { t[7] = (char)('0' + a); t[8] = (char)('0' + b); t[9] = 0; }
    else   { t[7] = (char)('0' + b); t[8] = 0; }
}

/* topmost-first hit tests over live slots; -1 when nothing hit. The
 * focused window is drawn last (= on top), so probe it first. */
static int hit_probe(i64 px, i64 py, int close_box)
{
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < MAXW; i++) {
            if (!alive[i] || (pass == 0) != (i == focus))
                continue;
            const gfx_win_t *w = &wins[i];
            if (close_box) {
                int cbx = w->x + w->w - WIN_TB;
                if (px >= cbx && px < cbx + WIN_TB - 6
                 && py >= w->y + 3 && py < w->y + 3 + WIN_TB - 6)
                    return i;
            } else {
                if (px >= w->x && px < w->x + w->w
                 && py >= w->y && py < w->y + WIN_TB)
                    return i;
            }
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

    switch (kinds[i]) {
    case 0:
        draw_text(w->x + 14, w->y + 32, "XHG TURBO X WINDOW MANAGER", 0x00E5FF, 1);
        draw_text(w->x + 14, w->y + 48, "N SPAWNS A WINDOW", 0x9E9E9E, 1);
        draw_text(w->x + 14, w->y + 64, "X CLOSES ONE", 0x9E9E9E, 1);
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

    draw_text(64, 48, "XHG TURBO X V0.20", 0xFFFFFF, 3);
    hline(64, 64 + text_w(17, 3), 78, 0xFFFFFF);
    draw_text(64, 100, "TAB FOCUS  WASD MOVE  DRAG TITLE  N NEW  X CLOSE  M MAX  Q QUIT",
              0xFFFFFF, 1);
    draw_taskbar();

    /* unfocused first, focused last: focus raises on top */
    for (int i = 0; i < MAXW; i++)
        if (alive[i] && i != focus)
            draw_window(i);
    draw_window(focus);

    draw_cursor();
}

void _start(long argc, char **argv)
{
    (void)argc; (void)argv;

    if (gfx_init() != 0)
        gfx_exit_bad();

    for (int i = 0; i < 3; i++)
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
        case '\t': {                     /* next live slot (V0.19) */
            int f = focus;
            do { f = (f + 1) % MAXW; } while (!alive[f]);
            focus = f; moved = 1; break;
        }
        case 'w':  if (!maxed[focus]) { w->y -= 16; moved = 1; } break;
        case 's':  if (!maxed[focus]) { w->y += 16; moved = 1; } break;
        case 'a':  if (!maxed[focus]) { w->x -= 16; moved = 1; } break;
        case 'd':  if (!maxed[focus]) { w->x += 16; moved = 1; } break;
        case 'q':  gfx_exit_ok(42); break;
        case 'm': {                      /* V0.20: maximize / restore */
            if (maxed[focus]) {
                w->x = savedr[focus][0]; w->y = savedr[focus][1];
                w->w = savedr[focus][2]; w->h = savedr[focus][3];
                maxed[focus] = 0;
            } else {
                savedr[focus][0] = w->x; savedr[focus][1] = w->y;
                savedr[focus][2] = w->w; savedr[focus][3] = w->h;
                w->x = 0; w->y = 0; w->w = GFX_W; w->h = 744;
                maxed[focus] = 1;
            }
            moved = 1;
            break;
        }
        case 'n':                        /* V0.19: spawn a window */
            if (nwin < MAXW) {
                static const u32 pal[3][4] = {
                    { 0xB71C1C, 0xD32F2F, 0x1B1010, 0xFF8A80 },
                    { 0xF57F17, 0xFBC02D, 0x1A1800, 0xFFE57F },
                    { 0x1B5E20, 0x388E3C, 0x0E1A0F, 0xA5D6A7 },
                };
                int slot = -1;
                for (int i = 0; i < MAXW; i++)
                    if (!alive[i]) { slot = i; break; }
                if (slot < 0)
                    break;
                gfx_win_t *nw = &wins[slot];
                int kk = spawn_count % 3;
                kinds[slot] = kk;
                nw->x = 60 + (spawn_count % 5) * 48;
                nw->y = 100 + (spawn_count % 4) * 40;
                nw->w = 300; nw->h = 200;
                nw->border = pal[kk][0]; nw->tbcol = pal[kk][1];
                nw->bgcol = pal[kk][2];  nw->txtcol = pal[kk][3];
                set_title(slot, spawn_count + 4);
                nw->title = titles[slot];
                alive[slot] = 1;
                focus = slot;
                nwin++; spawn_count++;
                moved = 1;
            }
            break;
        default:   break;
        }
        if (moved && k >= 0 && k != 'q')
            clamp_win(w);
        if (mev) {
            mbtn = nb;
            mx += dx; my += dy;
            if (mx < 0) mx = 0;
            if (my < 0) my = 0;
            if (mx > (i64)GFX_W - 1)  mx = (i64)GFX_W - 1;
            if (my > (i64)GFX_H - 1)  my = (i64)GFX_H - 1;
            /* V0.18 drag + V0.19 close state machine */
            if (mbtn & 1) {
                if (drag < 0) {              /* press: close or grab */
                    int hit = hit_probe(mx, my, 1);
                    if (hit >= 0 && nwin > 1) {   /* close box */
                        alive[hit] = 0;
                        nwin--;
                        if (focus == hit)     /* hand focus to the top */
                            for (int i = MAXW - 1; i >= 0; i--)
                                if (alive[i]) { focus = i; break; }
                        moved = 1;
                    } else {
                        hit = hit_probe(mx, my, 0);   /* title bar */
                        if (hit >= 0) {
                            focus = hit;         /* grabbed window raises */
                            if (!maxed[hit]) {   /* V0.20: maximized won't drag */
                                drag = hit;
                                grab_dx = mx - wins[hit].x;
                                grab_dy = my - wins[hit].y;
                            }
                        }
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
        if (moved)
            draw_all();
    }
}
