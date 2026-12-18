/* XHG Turbo X V0.22 — gfxdemo: keyboard + mouse window manager seed
 * (lingguang rewrite).
 *
 * V0.22 adds dirty-rectangle redraw: instead of repainting the whole
 * 1024x768 scene on every event, each event damages only the rects it
 * touches (old/new window rects incl. the +5 drop shadow, cursor
 * crosshair, popup menu) and draw_all repaints just their bounding
 * box, clipped via the new gfx.h clip lock. Pressing R toggles dirty
 * mode on/off and prints the framebuffer-write count of the previous
 * stretch to serial, so the saving is measurable. The V0.21 machinery
 * stays — START button with NEW WINDOW / MAXIMIZE popup, maximize/
 * restore with per-slot saved rects, dynamic window set, title-bar
 * dragging, Q quits with code 42, crosshair cursor red while the
 * left button is held.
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

/* V0.21 START menu: popup above the taskbar, two items */
#define MENU_X  8
#define MENU_Y  696
#define MENU_W  150
#define MENU_IH 22
#define MENU_N  2
static int menu_open;

/* V0.22 dirty-rectangle redraw: events damage rects, draw_all
 * repaints only the damage bounding box (or everything in full
 * mode / when damage grows past the fallback threshold). */
static int dirty_mode = 1;
static int dmg_full = 1;                 /* next redraw paints all */
static int dmg_x0, dmg_y0, dmg_x1, dmg_y1;   /* bounding box, inclusive */
static long draw_count;                  /* V0.22 debug: draw_all calls */

static void dmg_all(void) { dmg_full = 1; }

static void dmg_add(int x0, int y0, int x1, int y1)
{
    if (dmg_full)
        return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (i64)GFX_W - 1)  x1 = (i64)GFX_W - 1;
    if (y1 > (i64)GFX_H - 1)  y1 = (i64)GFX_H - 1;
    if (x0 > x1 || y0 > y1)
        return;
    if (dmg_x0 > dmg_x1) {               /* first rect */
        dmg_x0 = x0; dmg_y0 = y0; dmg_x1 = x1; dmg_y1 = y1;
    } else {
        if (x0 < dmg_x0) dmg_x0 = x0;
        if (y0 < dmg_y0) dmg_y0 = y0;
        if (x1 > dmg_x1) dmg_x1 = x1;
        if (y1 > dmg_y1) dmg_y1 = y1;
    }
    /* past the fallback point, a full repaint is cheaper */
    if ((i64)(dmg_x1 - dmg_x0 + 1) * (dmg_y1 - dmg_y0 + 1)
        > (i64)GFX_W * GFX_H * 3 / 5)
        dmg_all();
}

/* window rect incl. the +5 drop shadow and 1px border */
static void dmg_win(const gfx_win_t *w)
{
    dmg_add(w->x, w->y, w->x + w->w + 5, w->y + w->h + 5);
}

static void dmg_cursor(i64 cx, i64 cy)
{
    dmg_add(cx - 4, cy - 4, cx + 4, cy + 4);
}

static void dmg_menu(void)
{
    dmg_add(MENU_X, MENU_Y, MENU_X + MENU_W, MENU_Y + MENU_N * MENU_IH + 8);
}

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

/* V0.21: shared actions for the keyboard and the START menu */
static void spawn_win(void)
{
    if (nwin >= MAXW)
        return;
    static const u32 pal[3][4] = {
        { 0xB71C1C, 0xD32F2F, 0x1B1010, 0xFF8A80 },
        { 0xF57F17, 0xFBC02D, 0x1A1800, 0xFFE57F },
        { 0x1B5E20, 0x388E3C, 0x0E1A0F, 0xA5D6A7 },
    };
    int slot = -1;
    for (int i = 0; i < MAXW; i++)
        if (!alive[i]) { slot = i; break; }
    if (slot < 0)
        return;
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
}

static void toggle_max(int i)
{
    gfx_win_t *w = &wins[i];
    if (maxed[i]) {
        w->x = savedr[i][0]; w->y = savedr[i][1];
        w->w = savedr[i][2]; w->h = savedr[i][3];
        maxed[i] = 0;
    } else {
        savedr[i][0] = w->x; savedr[i][1] = w->y;
        savedr[i][2] = w->w; savedr[i][3] = w->h;
        w->x = 0; w->y = 0; w->w = GFX_W; w->h = 744;
        maxed[i] = 1;
    }
}

static void draw_taskbar(void)
{
    fill_rect(0, 744, 1024, 24, 0x222222);
    hline(0, 1023, 744, 0x000000);
    fill_rect(8, 748, 56, 16, 0x1E88E5);
    draw_text(14, 752, "START", 0xFFFFFF, 1);
}

/* V0.21: START popup menu, drawn above the taskbar on top of windows */
static void draw_menu(void)
{
    fill_rect(MENU_X, MENU_Y, MENU_W, MENU_N * MENU_IH + 8, 0x2B2B2B);
    hline(MENU_X, MENU_X + MENU_W - 1, MENU_Y, 0x555555);
    hline(MENU_X, MENU_X + MENU_W - 1, MENU_Y + MENU_N * MENU_IH + 7, 0x555555);
    draw_text(MENU_X + 10, MENU_Y + 7, "NEW WINDOW", 0xFFFFFF, 1);
    draw_text(MENU_X + 10, MENU_Y + MENU_IH + 7, "MAXIMIZE", 0xFFFFFF, 1);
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
    int bx0, by0, bx1, by1;

    if (dmg_full) {                       /* V0.22: full repaint */
        bx0 = 0; by0 = 0; bx1 = GFX_W - 1; by1 = GFX_H - 1;
    } else {
        if (dmg_x0 > dmg_x1)
            return;                       /* nothing damaged */
        bx0 = dmg_x0; by0 = dmg_y0; bx1 = dmg_x1; by1 = dmg_y1;
    }
    draw_count++;

    /* V0.22: lock the damage rect as the outer clip — win_draw's
     * internal clip management intersects with it instead of
     * replacing it, so only the damaged area is touched. */
    clip_lock_set(bx0, by0, bx1 + 1, by1 + 1);

    for (int y = by0; y <= by1; y++)
        for (int x = bx0; x <= bx1; x++)
            put_px(x, y, bg_px(x, y));

    draw_text(64, 48, "XHG TURBO X V0.22", 0xFFFFFF, 3);
    hline(64, 64 + text_w(17, 3), 78, 0xFFFFFF);
    draw_text(64, 100, "TAB FOCUS  WASD MOVE  DRAG TITLE  N NEW  X CLOSE  M MAX  START  Q QUIT",
              0xFFFFFF, 1);
    draw_taskbar();

    /* unfocused first, focused last: focus raises on top; a window
     * only repaints when its rect (incl. +5 shadow) meets the damage */
    for (int i = 0; i < MAXW; i++)
        if (alive[i] && i != focus
         && wins[i].x <= bx1 && wins[i].x + wins[i].w + 5 > bx0
         && wins[i].y <= by1 && wins[i].y + wins[i].h + 5 > by0)
            draw_window(i);
    if (wins[focus].x <= bx1 && wins[focus].x + wins[focus].w + 5 > bx0
     && wins[focus].y <= by1 && wins[focus].y + wins[focus].h + 5 > by0)
        draw_window(focus);

    /* win_end left the clip at the focus window's client: re-lock the
     * damage rect for the layers above the windows */
    clip_set(bx0, by0, bx1 + 1, by1 + 1);

    /* a maximized window's +5 drop shadow overhangs onto the taskbar
     * (windows are clamped above y=744, so only the shadow reaches it):
     * repaint the taskbar so the bar stays clean */
    for (int i = 0; i < MAXW; i++)
        if (alive[i] && maxed[i]) { draw_taskbar(); break; }

    if (menu_open)
        draw_menu();

    draw_cursor();

    clip_lock_off();

    dmg_full = 0;
    dmg_x0 = 1; dmg_y0 = 0; dmg_x1 = 0; dmg_y1 = 0;   /* empty again */
}

/* V0.22: print "<head><n> BOX=x0,y0-x1,y1\n" to serial (SYS_WRITE) */
static void print_stat(const char *head, long n)
{
    char buf[64];
    int p = 0;
    while (head[p] && p < (int)sizeof(buf) - 32)
        buf[p] = head[p], p++;
    char num[12];
    int d = 0;
    if (n == 0)
        num[d++] = '0';
    while (n > 0) {
        num[d++] = (char)('0' + (int)(n % 10));
        n /= 10;
    }
    while (d > 0)
        buf[p++] = num[--d];
    /* last damage box, for debugging */
    const char *tail = " BOX=";
    for (d = 0; tail[d]; d++)
        buf[p++] = tail[d];
    long v[4] = { dmg_x0, dmg_y0, dmg_x1, dmg_y1 };
    for (int i = 0; i < 4; i++) {
        if (i == 1 || i == 3)
            buf[p++] = ',';
        if (i == 2)
            buf[p++] = '-';
        long u = v[i];
        d = 0;
        if (u == 0)
            num[d++] = '0';
        while (u > 0) {
            num[d++] = (char)('0' + (int)(u % 10));
            u /= 10;
        }
        while (d > 0)
            buf[p++] = num[--d];
    }
    /* V0.22 debug: draw_all calls since last print */
    const char *ev = " EV=";
    for (d = 0; ev[d]; d++)
        buf[p++] = ev[d];
    {
        long u = draw_count;
        d = 0;
        if (u == 0)
            num[d++] = '0';
        while (u > 0) {
            num[d++] = (char)('0' + (int)(u % 10));
            u /= 10;
        }
        while (d > 0)
            buf[p++] = num[--d];
    }
    draw_count = 0;
    buf[p++] = '\n';
    gfx_sc3(XHG_SYS_WRITE, (u64)buf, (u64)p);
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
        /* V0.22: snapshot the scene so the damage diff after the
         * event covers every rect the event actually touched */
        gfx_win_t oldw[MAXW];
        int olda[MAXW], ofocus = focus, omenu = menu_open;
        i64 omx = mx, omy = my;
        for (int i = 0; i < MAXW; i++) {
            oldw[i] = wins[i];
            olda[i] = alive[i];
        }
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
        case 'r': {                      /* V0.22: dirty-redraw toggle+stats */
            static const char m1[] = "REDRAW MODE=DIRTY PX=";
            static const char m2[] = "REDRAW MODE=FULL PX=";
            print_stat(dirty_mode ? m1 : m2, px_count_get());
            px_count_reset();
            dirty_mode = !dirty_mode;
            /* no dmg_all() here: FULL keeps the screen complete, so
             * switching back to DIRTY can continue from empty damage;
             * pending dirty rects are simply absorbed by FULL mode */
            break;
        }
        case 'm':                        /* V0.20: maximize / restore */
            toggle_max(focus);
            moved = 1;
            break;
        case 'n':                        /* V0.19: spawn a window */
            spawn_win();
            moved = 1;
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
            /* V0.21 START menu, then V0.18 drag + V0.19 close */
            if (mbtn & 1) {
                if (drag < 0) {              /* press */
                    if (mx >= 8 && mx < 64 && my >= 748 && my < 764) {
                        menu_open = !menu_open;   /* START button */
                        moved = 1;
                    } else if (menu_open) {
                        if (mx >= MENU_X && mx < MENU_X + MENU_W
                         && my >= MENU_Y && my < MENU_Y + MENU_N * MENU_IH + 8) {
                            int item = (int)((my - MENU_Y) / MENU_IH);
                            menu_open = 0;
                            if (item == 0) spawn_win();      /* NEW WINDOW */
                            else if (item == 1) toggle_max(focus);  /* MAXIMIZE */
                        } else {
                            menu_open = 0;   /* click outside: dismiss only */
                        }
                        moved = 1;
                    } else {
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
            /* V0.22: diff the snapshot into damage rects */
            if (!dirty_mode) {
                dmg_all();
            } else {
                for (int i = 0; i < MAXW; i++) {
                    if (olda[i] && alive[i]) {
                        if (oldw[i].x != wins[i].x || oldw[i].y != wins[i].y
                         || oldw[i].w != wins[i].w || oldw[i].h != wins[i].h) {
                            dmg_win(&oldw[i]);
                            dmg_win(&wins[i]);
                        }
                    } else if (olda[i]) {
                        dmg_win(&oldw[i]);       /* closed */
                    } else if (alive[i]) {
                        dmg_win(&wins[i]);       /* spawned */
                    }
                }
                if (ofocus != focus) {           /* border + z-order change */
                    dmg_win(&oldw[ofocus]);
                    dmg_win(&wins[focus]);
                }
                if (omenu != menu_open)
                    dmg_menu();
                dmg_cursor(omx, omy);
                dmg_cursor(mx, my);
            }
            draw_all();
        }
    }
}
