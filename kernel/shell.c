/* XHG Turbo X V0.5 — interactive shell (lingguang rewrite).
 * Reads a line from the PS/2 keyboard (echo + backspace), then
 * dispatches a small built-in command set. Runs forever.
 */
#include "xhg.h"

#define LINE_MAX 128

static int xhg_streq(const char *a, const char *b);

static void put_u64(u64 v)
{
    char buf[21];
    int i = 20;
    buf[i] = 0;
    if (v == 0) {
        console_puts("0");
        return;
    }
    while (v) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    console_puts(&buf[i]);
}

static void cmd_help(void)
{
    console_puts("commands:\n");
    console_puts("  help    - this list\n");
    console_puts("  version - kernel version\n");
    console_puts("  echo    - echo <text...>\n");
    console_puts("  ticks   - timer ticks since boot\n");
    console_puts("  uptime  - seconds since boot (PIT ~100Hz)\n");
    console_puts("  clear   - clear the screen\n");
}

static void cmd_uptime(void)
{
    put_u64(xhg_ticks / 100);
    console_puts(" s\n");
}

void shell_run(void)
{
    char line[LINE_MAX];
    int len;

    console_puts("\nxhg shell ready. type 'help'.\n");
    for (;;) {
        console_puts("xhg> ");
        len = 0;
        for (;;) {
            int c = keyboard_getchar();
            if (c == '\n') {
                console_putc('\n');
                break;
            }
            if (c == '\b') {
                if (len > 0) {
                    len--;
                    console_putc('\b');
                }
                continue;
            }
            if (c >= ' ' && c <= '~') {
                if (len < LINE_MAX - 1) {
                    line[len++] = (char)c;
                    console_putc((char)c);
                }
            }
        }
        line[len] = 0;

        /* skip leading spaces */
        char *p = line;
        while (*p == ' ')
            p++;
        if (*p == 0)
            continue;

        if (xhg_streq(p, "help")) {
            cmd_help();
        } else if (xhg_streq(p, "version")) {
            console_puts(XHG_VERSION_STRING " (lingguang rewrite)\n");
        } else if (xhg_streq(p, "ticks")) {
            put_u64(xhg_ticks);
            console_puts("\n");
        } else if (xhg_streq(p, "uptime")) {
            cmd_uptime();
        } else if (xhg_streq(p, "clear")) {
            console_clear();
        } else if (p[0] == 'e' && p[1] == 'c' && p[2] == 'h' && p[3] == 'o'
                   && (p[4] == ' ' || p[4] == 0)) {
            console_puts(p + 4);
            console_puts("\n");
        } else {
            console_puts("unknown command: ");
            console_puts(p);
            console_puts(" (try 'help')\n");
        }
    }
}

/* tiny helper: exact match */
static int xhg_streq(const char *a, const char *b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
