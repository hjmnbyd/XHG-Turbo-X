/* XHG Turbo X V0.8 — interactive shell (lingguang rewrite).
 * Reads a line from the PS/2 keyboard (echo + backspace), tokenizes it
 * into argc/argv, and dispatches the built-in command set. Runs forever.
 * V0.8 adds: run grow (demand paging), and tasks now runs the
 * fork + pipe demo on the 8-slot dynamic task table.
 */
#include "xhg.h"

#define LINE_MAX 128
#define ARGV_MAX 8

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
    console_puts("  meminfo - kernel heap usage\n");
    console_puts("  run     - run the ring-3 demo program\n");
    console_puts("  run crash - run the crash-isolation demo\n");
    console_puts("  run grow  - run the demand-paging demo\n");
    console_puts("  tasks   - run the fork + pipe demo\n");
    console_puts("  clear   - clear the screen\n");
}

static void cmd_uptime(void)
{
    put_u64(xhg_ticks / 100);
    console_puts(" s\n");
}

/* ---- ring-3 demos (programs embedded via user_prog.S) ---- */
extern const u8 user_prog_start[];
extern const u8 user_prog_end[];
extern const u8 user_fork_start[];
extern const u8 user_fork_end[];
extern const u8 user_grow_start[];
extern const u8 user_grow_end[];
extern const u8 user_crash_start[];
extern const u8 user_crash_end[];

static void load_prog(const u8 *start, const u8 *end)
{
    u64 size = (u64)(end - start);
    u8 *dst = (u8 *)0x02000000ull;
    for (u64 i = 0; i < size; i++)
        dst[i] = start[i];
}

static void put_i64(i64 v)
{
    if (v < 0) {
        console_puts("-");
        put_u64((u64)(-(v + 1)) + 1);
        return;
    }
    put_u64((u64)v);
}

static void cmd_run(int crash, int grow)
{
    const u8 *start = grow    ? user_grow_start
                    : crash   ? user_crash_start
                              : user_prog_start;
    const u8 *end   = grow    ? user_grow_end
                    : crash   ? user_crash_end
                              : user_prog_end;

    console_puts("run: loading ");
    put_u64((u64)(end - start));
    console_puts(" bytes at 0x02000000, dropping to ring 3...\n");

    load_prog(start, end);
    user_rsp0_reset();
    user_go(0x02000000ull, 0x02400000ull);

    console_puts("run: back in kernel, user exit code = ");
    put_i64(xhg_exit_code);
    if (crash && xhg_exit_code < 0)
        console_puts(" (crash isolated)");
    console_puts("\n");
}

static void cmd_tasks(void)
{
    console_puts("tasks: fork+pipe demo, quantum 15 ticks...\n");
    load_prog(user_fork_start, user_fork_end);
    user_rsp0_reset();
    tasks_go(0x02000000ull);         /* parks the shell stack, iretq's
                                      * into task 0; the task layer
                                      * trampolines back here */
    console_puts("tasks: all tasks done, back in kernel\n");
}

/* ---- line tokenizer: split on spaces into argv ---- */
static char *argv[ARGV_MAX];
static int   argc;

static void tokenize(char *line)
{
    char *p = line;
    argc = 0;
    while (*p && argc < ARGV_MAX) {
        while (*p == ' ')
            p++;
        if (*p == 0)
            break;
        argv[argc++] = p;
        while (*p && *p != ' ')
            p++;
        if (*p)
            *p++ = 0;
    }
}

void shell_run(void)
{
    char *line;
    int len;

    /* the line buffer is a genuine heap client: meminfo shows it live */
    line = kmalloc(LINE_MAX);
    if (line == 0) {
        console_puts("shell: heap exhausted, cannot start\n");
        return;
    }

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

        tokenize(line);
        if (argc == 0)
            continue;

        if (xhg_streq(argv[0], "help")) {
            cmd_help();
        } else if (xhg_streq(argv[0], "version")) {
            console_puts(XHG_VERSION_STRING " (lingguang rewrite)\n");
        } else if (xhg_streq(argv[0], "ticks")) {
            put_u64(xhg_ticks);
            console_puts("\n");
        } else if (xhg_streq(argv[0], "uptime")) {
            cmd_uptime();
        } else if (xhg_streq(argv[0], "clear")) {
            console_clear();
        } else if (xhg_streq(argv[0], "meminfo")) {
            kmeminfo();
        } else if (xhg_streq(argv[0], "run")) {
            cmd_run(argc > 1 && xhg_streq(argv[1], "crash"),
                    argc > 1 && xhg_streq(argv[1], "grow"));
        } else if (xhg_streq(argv[0], "tasks")) {
            cmd_tasks();
        } else if (xhg_streq(argv[0], "echo")) {
            for (int i = 1; i < argc; i++) {
                if (i > 1)
                    console_puts(" ");
                console_puts(argv[i]);
            }
            console_puts("\n");
        } else {
            console_puts("unknown command: ");
            console_puts(argv[0]);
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
