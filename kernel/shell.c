/* XHG Turbo X V0.11 — interactive shell (lingguang rewrite).
 * Reads a line from the PS/2 keyboard (echo + backspace), tokenizes it
 * into argc/argv, and dispatches the built-in command set. Runs forever.
 * V0.11 adds: program arguments — run/tasks/runbg build an argv block
 * on the user stack and launch with RDI=argc, RSI=argv — plus the new
 * demos: tasks ping / tasks alarm / tasks prio / run args.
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
    console_puts("  run <name> - run a ring-3 demo (extra words = argv):\n");
    console_puts("     hello | crash | grow | brk | fs | args | hotp | gfx\n");
    console_puts("  tasks [name] - scheduler demos:\n");
    console_puts("     fork (default) | wait | kill | sig | sigq | schedstat | fsdir | disk | dfs | pipeb | pipewb | ping | alarm | prio\n");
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
extern const u8 user_schedstat_start[];
extern const u8 user_schedstat_end[];
extern const u8 user_fsdir_start[];
extern const u8 user_fsdir_end[];
extern const u8 user_disk_start[];
extern const u8 user_disk_end[];
extern const u8 user_dfs_start[];
extern const u8 user_dfs_end[];
extern const u8 user_sigq_start[];
extern const u8 user_sigq_end[];
extern const u8 user_pipewb_start[];
extern const u8 user_pipewb_end[];
extern const u8 user_fs_start[];
extern const u8 user_fs_end[];
extern const u8 user_ping_start[];
extern const u8 user_ping_end[];
extern const u8 user_alarm_start[];
extern const u8 user_alarm_end[];
extern const u8 user_prio_start[];
extern const u8 user_prio_end[];
extern const u8 user_args_start[];
extern const u8 user_args_end[];
extern const u8 user_hotp_start[];
extern const u8 user_hotp_end[];
extern const u8 user_gfx_start[];
extern const u8 user_gfx_end[];
extern const u8 user_notes_start[];
extern const u8 user_notes_end[];
extern const u8 user_bigpipe_start[];
extern const u8 user_bigpipe_end[];
extern const u8 user_bigfile_start[];
extern const u8 user_bigfile_end[];
extern const u8 user_dirs_start[];
extern const u8 user_dirs_end[];
extern const u8 user_rename_start[];
extern const u8 user_rename_end[];
extern const u8 user_append_start[];
extern const u8 user_append_end[];
extern const u8 user_write_start[];
extern const u8 user_write_end[];
extern const u8 user_trunc_start[];
extern const u8 user_trunc_end[];
extern const u8 user_ed_start[];
extern const u8 user_ed_end[];
extern const u8 user_wc_start[];
extern const u8 user_wc_end[];
extern const u8 user_report_start[];
extern const u8 user_report_end[];
extern const u8 user_eofpipe_start[];
extern const u8 user_eofpipe_end[];
extern const u8 user_bench_start[];
extern const u8 user_bench_end[];
extern const u8 user_nic_start[];
extern const u8 user_nic_end[];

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
    { "args",  user_args_start,  user_args_end  },
    { "hotp",  user_hotp_start,  user_hotp_end  },
    { "gfx",   user_gfx_start,   user_gfx_end   },
    { "notes", user_notes_start, user_notes_end },
    { "bigpipe", user_bigpipe_start, user_bigpipe_end },
    { "bigfile", user_bigfile_start, user_bigfile_end },
    { "dirs",    user_dirs_start,    user_dirs_end },
    { "mv",      user_rename_start,  user_rename_end },
    { "log",     user_append_start,  user_append_end },
    { "wr",      user_write_start,   user_write_end },
    { "trunc",   user_trunc_start,   user_trunc_end },
    { "ed",      user_ed_start,      user_ed_end },
    { "wc",      user_wc_start,      user_wc_end },
    { "report",  user_report_start,  user_report_end },
    { "bench",   user_bench_start,   user_bench_end },
    { "nic",     user_nic_start,     user_nic_end },
};
#define NPROGS (sizeof(progs) / sizeof(progs[0]))

/* V0.11: build an argv block on the user stack (top 0x02400000):
 *   [argc][argv0..argvN-1][NULL][strings...]
 * Returns the RSP the program should start with (16-aligned); the
 * argv array itself sits at rsp+8. */
#define USER_STACK_TOP 0x02400000ull

static u64 build_argv(int count, char **tokens)
{
    u64 strings_size = 0;
    for (int i = 0; i < count; i++) {
        const char *s = tokens[i];
        while (*s) {
            strings_size++;
            s++;
        }
        strings_size++;                       /* NUL */
    }
    u64 block = 8 + 8 * ((u64)count + 1) + strings_size;
    u64 rsp = (USER_STACK_TOP - block) & ~15ull;

    u64 *args = (u64 *)rsp;
    args[0] = (u64)count;
    u8 *sp = (u8 *)(rsp + 8 + 8 * ((u64)count + 1));
    for (int i = 0; i < count; i++) {
        args[1 + i] = (u64)sp;
        const char *s = tokens[i];
        while (*s)
            *sp++ = (u8)*s++;
        *sp++ = 0;
    }
    args[1 + count] = 0;                      /* argv[argc] = NULL */
    return rsp;
}

/* Assemble the program's argv: argv[0] = program name, then any extra
 * words from the shell line. Returns argc and fills out_argv. */
static int prog_argv(char **out_argv, const char *name, int argc, char **argv)
{
    int n = 0;
    out_argv[n++] = (char *)name;
    for (int i = 2; i < argc && n < ARGV_MAX; i++)
        out_argv[n++] = argv[i];
    return n;
}

static void cmd_run(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "hello";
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
        console_puts("' (try hello crash grow brk fs args)\n");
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

    char *pargs[ARGV_MAX];
    int pargc = prog_argv(pargs, name, argc, argv);
    u64 rsp = build_argv(pargc, pargs);

    user_rsp0_reset();
    user_go_argv(entry, rsp, (u64)pargc, rsp + 8);

    console_puts("run: back in kernel, user exit code = ");
    put_i64(xhg_exit_code);
    console_puts("\n");
}

static void cmd_tasks(int argc, char **argv)
{
    const char *name = argc > 1 ? argv[1] : "fork";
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
    } else if (xhg_streq(name, "schedstat")) {
        start = user_schedstat_start;
        end   = user_schedstat_end;
    } else if (xhg_streq(name, "fsdir")) {
        start = user_fsdir_start;
        end   = user_fsdir_end;
    } else if (xhg_streq(name, "disk")) {
        start = user_disk_start;
        end   = user_disk_end;
    } else if (xhg_streq(name, "dfs")) {
        start = user_dfs_start;
        end   = user_dfs_end;
    } else if (xhg_streq(name, "sigq")) {
        start = user_sigq_start;
        end   = user_sigq_end;
    } else if (xhg_streq(name, "pipewb")) {
        start = user_pipewb_start;
        end   = user_pipewb_end;
    } else if (xhg_streq(name, "ping")) {
        start = user_ping_start;
        end   = user_ping_end;
    } else if (xhg_streq(name, "alarm")) {
        start = user_alarm_start;
        end   = user_alarm_end;
    } else if (xhg_streq(name, "prio")) {
        start = user_prio_start;
        end   = user_prio_end;
    } else if (xhg_streq(name, "bigpipe")) {
        start = user_bigpipe_start;
        end   = user_bigpipe_end;
    } else if (xhg_streq(name, "bigfile")) {
        start = user_bigfile_start;
        end   = user_bigfile_end;
    } else if (xhg_streq(name, "dirs")) {
        start = user_dirs_start;
        end   = user_dirs_end;
    } else if (xhg_streq(name, "mv")) {
        start = user_rename_start;
        end   = user_rename_end;
    } else if (xhg_streq(name, "log")) {
        start = user_append_start;
        end   = user_append_end;
    } else if (xhg_streq(name, "wr")) {
        start = user_write_start;
        end   = user_write_end;
    } else if (xhg_streq(name, "trunc")) {
        start = user_trunc_start;
        end   = user_trunc_end;
    } else if (xhg_streq(name, "ed")) {
        start = user_ed_start;
        end   = user_ed_end;
    } else if (xhg_streq(name, "wc")) {
        start = user_wc_start;
        end   = user_wc_end;
    } else if (xhg_streq(name, "eofpipe")) {
        start = user_eofpipe_start;
        end   = user_eofpipe_end;
    } else if (xhg_streq(name, "bench")) {
        start = user_bench_start;
        end   = user_bench_end;
    } else if (!xhg_streq(name, "fork")) {
        console_puts("tasks: unknown demo '");
        console_puts(name);
        console_puts("' (try fork wait kill sig pipeb ping alarm prio)\n");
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

    char *pargs[ARGV_MAX];
    int pargc = prog_argv(pargs, name, argc, argv);
    u64 rsp = build_argv(pargc, pargs);

    user_rsp0_reset();
    tasks_go_argv(entry, rsp, (u64)pargc, rsp + 8);
                                 /* parks the shell stack, iretq's
                                  * into task 0; the task layer
                                  * trampolines back here */
    console_puts("tasks: all tasks done, back in kernel\n");
}

/* ---- background tasks ----
 * runbg launches the bg demo as a real ring-3 task and comes back to
 * the prompt immediately: the timer tick alternates between the task
 * and this poll loop, so typed commands still run. */
static int bg_busy;                  /* inside cmd_runbg's poll loop */

static void cmd_runbg(int argc, char **argv)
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

    char *pargs[ARGV_MAX];
    int pargc = prog_argv(pargs, "bgdemo", argc, argv);
    u64 rsp = build_argv(pargc, pargs);

    user_rsp0_reset();
    bg_busy = 1;
    tasks_go_bg_argv(entry, rsp, (u64)pargc, rsp + 8);
                                 /* returns on every yield-back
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
            cmd_run(argc, argv);
        }
    } else if (xhg_streq(argv[0], "tasks")) {
        if (task_bg_active()) {
            console_puts("tasks: finish the background task first\n");
        } else {
            cmd_tasks(argc, argv);
        }
    } else if (xhg_streq(argv[0], "runbg")) {
        cmd_runbg(argc, argv);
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
