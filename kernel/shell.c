/* XHG Turbo X V0.10 — interactive shell (lingguang rewrite).
 * Reads a line from the PS/2 keyboard (echo + backspace), tokenizes it
 * into argc/argv, and dispatches the built-in command set. Runs forever.
 * V0.10 adds: run fs (ramfs demo), tasks sig / tasks pipeb, and the
 * ELF loader — every embedded program is now a real ELF64 image whose
 * entry point comes from e_entry.
 */
#include "xhg.h"

#define LINE_MAX 128
#define ARGV_MAX 8

static int xhg_streq(const char *a, const char *b);
static void dispatch(char *line);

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

static void put_i64(i64 v)
{
    if (v < 0) {
        console_puts("-");
        put_u64((u64)(-(v + 1)) + 1);
        return;
    }
    put_u64((u64)v);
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
    console_puts("  run <name> - run a ring-3 demo:\n");
    console_puts("     hello | crash | grow | brk | fs\n");
    console_puts("  tasks [name] - scheduler demos:\n");
    console_puts("     fork (default) | wait | kill | sig | pipeb\n");
    console_puts("  runbg   - background task; shell stays live\n");
    console_puts("  jobs    - background task status\n");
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
extern const u8 user_wait_start[];
extern const u8 user_wait_end[];
extern const u8 user_kill_start[];
extern const u8 user_kill_end[];
extern const u8 user_brk_start[];
extern const u8 user_brk_end[];
extern const u8 user_bg_start[];
extern const u8 user_bg_end[];
extern const u8 user_sig_start[];
extern const u8 user_sig_end[];
extern const u8 user_pipeb_start[];
extern const u8 user_pipeb_end[];
extern const u8 user_fs_start[];
extern const u8 user_fs_end[];

/* V0.10: load an embedded ELF64 image and report its entry point.
 * Returns 0 and sets *entry on success, -1 on a malformed image. */
static int load_prog(const u8 *start, const u8 *end, u64 *entry)
{
    return elf_load(start, (u64)(end - start), entry);
}

struct prog {
    const char *name;
    const u8   *start;
    const u8   *end;
};

static const struct prog progs[] = {
    { "hello", user_prog_start,  user_prog_end  },
    { "crash", user_crash_start, user_crash_end },
    { "grow",  user_grow_start,  user_grow_end  },
    { "brk",   user_brk_start,   user_brk_end   },
    { "fs",    user_fs_start,    user_fs_end    },
};
#define NPROGS (sizeof(progs) / sizeof(progs[0]))

static void cmd_run(const char *name)
{
    const u8 *start = 0, *end = 0;
    for (u64 i = 0; i < NPROGS; i++) {
        if (xhg_streq(progs[i].name, name)) {
            start = progs[i].start;
            end   = progs[i].end;
            break;
        }
    }
    if (start == 0) {
        console_puts("run: unknown program '");
        console_puts(name);
        console_puts("' (try hello crash grow brk fs)\n");
        return;
    }

    u64 entry = 0;
    if (load_prog(start, end, &entry) != 0) {
        console_puts("run: not a valid ELF64 image\n");
        return;
    }
    console_puts("run: ELF loaded, entry ");
    console_puthex(entry);
    console_puts(", dropping to ring 3...\n");

    user_rsp0_reset();
    user_go(entry, 0x02400000ull);

    console_puts("run: back in kernel, user exit code = ");
    put_i64(xhg_exit_code);
    console_puts("\n");
}

static void cmd_tasks(const char *name)
{
    const u8 *start = user_fork_start, *end = user_fork_end;
    if (xhg_streq(name, "wait")) {
        start = user_wait_start;
        end   = user_wait_end;
    } else if (xhg_streq(name, "kill")) {
        start = user_kill_start;
        end   = user_kill_end;
    } else if (xhg_streq(name, "sig")) {
        start = user_sig_start;
        end   = user_sig_end;
    } else if (xhg_streq(name, "pipeb")) {
        start = user_pipeb_start;
        end   = user_pipeb_end;
    } else if (!xhg_streq(name, "fork")) {
        console_puts("tasks: unknown demo '");
        console_puts(name);
        console_puts("' (try fork wait kill sig pipeb)\n");
        return;
    }

    u64 entry = 0;
    if (load_prog(start, end, &entry) != 0) {
        console_puts("tasks: not a valid ELF64 image\n");
        return;
    }
    console_puts("tasks: ");
    console_puts(name);
    console_puts(" demo, quantum 15 ticks...\n");
    user_rsp0_reset();
    tasks_go(entry);                 /* parks the shell stack, iretq's
                                      * into task 0; the task layer
                                      * trampolines back here */
    console_puts("tasks: all tasks done, back in kernel\n");
}

/* ---- background tasks ----
 * runbg launches the bg demo as a real ring-3 task and comes back to
 * the prompt immediately: the timer tick alternates between the task
 * and this poll loop, so typed commands still run. */
static int bg_busy;                  /* inside cmd_runbg's poll loop */

static void cmd_runbg(void)
{
    if (task_bg_active()) {
        console_puts("runbg: a background task is already running\n");
        return;
    }
    console_puts("runbg: bg demo launched, shell stays live (type commands)\n");
    u64 entry = 0;
    if (load_prog(user_bg_start, user_bg_end, &entry) != 0) {
        console_puts("runbg: not a valid ELF64 image\n");
        return;
    }
    user_rsp0_reset();
    bg_busy = 1;
    tasks_go_bg(entry);              /* returns on every yield-back
                                      * and for good when the task
                                      * exits */
    while (task_bg_active()) {
        /* poll available keystrokes; dispatch complete lines */
        static char line[LINE_MAX];
        static int len = 0;
        int c;
        while ((c = keyboard_poll()) >= 0) {
            if (c == '\n') {
                console_putc('\n');
                line[len] = 0;
                if (len)
                    dispatch(line);
                len = 0;
                console_puts("xhg(bg)> ");
            } else if (c == '\b') {
                if (len > 0) {
                    len--;
                    console_putc('\b');
                }
            } else if (c >= ' ' && c <= '~' && len < LINE_MAX - 1) {
                line[len++] = (char)c;
                console_putc((char)c);
            }
        }
        tasks_resume();              /* noreturn: back to the bg task */
    }
    bg_busy = 0;
    console_puts("runbg: background task finished, back in kernel\n");
}

static void cmd_jobs(void)
{
    if (task_bg_active()) {
        console_puts("jobs: 1 background task running (bg demo)\n");
    } else {
        console_puts("jobs: no background tasks\n");
    }
    (void)bg_busy;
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

static void dispatch(char *line)
{
    tokenize(line);
    if (argc == 0)
        return;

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
        if (task_bg_active()) {
            console_puts("run: finish the background task first\n");
        } else {
            cmd_run(argc > 1 ? argv[1] : "hello");
        }
    } else if (xhg_streq(argv[0], "tasks")) {
        if (task_bg_active()) {
            console_puts("tasks: finish the background task first\n");
        } else {
            cmd_tasks(argc > 1 ? argv[1] : "fork");
        }
    } else if (xhg_streq(argv[0], "runbg")) {
        cmd_runbg();
    } else if (xhg_streq(argv[0], "jobs")) {
        cmd_jobs();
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

        dispatch(line);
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
