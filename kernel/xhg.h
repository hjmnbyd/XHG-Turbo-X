/* XHG Turbo X — native 64-bit kernel public definitions.
 * V0.11: lingguang rewrite. On top of V0.10's signals/blocking pipe/
 * ramfs/ELF loader: multiple named pipes with blocking reads both
 * ways (PIPE_NEW/PUT/GET/GB/DEL), a bigger ramfs with delete
 * (FDEL), program arguments (argc/argv launch ABI), timer alarms
 * (ALARM) and task priorities (NICE).
 */
#pragma once

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;
typedef unsigned long  u64;
typedef signed char    i8;
typedef short          i16;
typedef int            i32;
typedef long           i64;

#define XHG_VERSION_MAJOR 0
#define XHG_VERSION_MINOR 32
#define XHG_VERSION_STRING "XHG Turbo X V0.52"

/* Native XHG64 kernel result codes. Negative values are errors. */
typedef enum {
    XHG_OK     = 0,
    XHG_EINVAL = -1,
    XHG_EFAULT = -2,
    XHG_ENOSYS = -3,
    XHG_EPERM  = -4,
    XHG_ERANGE = -5,
    XHG_ERESTART = -16              /* restart the syscall (blocked) */
} xhg_err_t;

/* Native XHG64 system-call identifiers. These are not Linux call numbers. */
#define XHG_SYS_EXIT    1
#define XHG_SYS_WRITE   2
#define XHG_SYS_VERSION 3
#define XHG_SYS_YIELD   4
#define XHG_SYS_TICKS   5
#define XHG_SYS_PID     6
#define XHG_SYS_FORK    7
#define XHG_SYS_PIPE_W  8
#define XHG_SYS_PIPE_R  9
#define XHG_SYS_WAIT    10
#define XHG_SYS_KILL    11
#define XHG_SYS_BRK     12
#define XHG_SYS_SIGNAL  13
#define XHG_SYS_SIGRET  14
#define XHG_SYS_PIPE_RB 15
#define XHG_SYS_FSAVE   16
#define XHG_SYS_FLOAD   17
#define XHG_SYS_FLS     18
#define XHG_SYS_PIPE_NEW 19
#define XHG_SYS_PIPE_PUT 20
#define XHG_SYS_PIPE_GET 21
#define XHG_SYS_PIPE_GB  22
#define XHG_SYS_PIPE_DEL 23
#define XHG_SYS_FDEL    24
#define XHG_SYS_ALARM   25
#define XHG_SYS_NICE    26
#define XHG_SYS_FBINFO  27
#define XHG_SYS_GETKEY  28
#define XHG_SYS_GETMOUSE 29
#define XHG_SYS_PIPE_WB 30          /* V0.23: blocking pipe write */
#define XHG_SYS_SCHEDSTAT 31        /* V0.25: scheduler statistics */
#define XHG_SYS_FMKDIR  32          /* V0.26: ramfs directory create */
#define XHG_SYS_FLSBUF  33          /* V0.26: ramfs list into buffer */
#define XHG_SYS_DREAD   34          /* V0.27: disk sector read */
#define XHG_SYS_DWRITE  35          /* V0.27: disk sector write */
#define XHG_SYS_PIPE_BIG 36         /* V0.32: big pipe, kmalloc'd ring */
#define XHG_SYS_PIPE_WOPEN 37       /* V0.44: attach a pipe write end */
#define XHG_SYS_PIPE_WCLOSE 38      /* V0.44: detach a pipe write end */
#define XHG_SYS_DREADS  39          /* V0.46: multi-sector disk read */
#define XHG_SYS_DWRITES 40          /* V0.46: multi-sector disk write */
#define XHG_SYS_NETINFO 41          /* V0.49: e1000 NIC MAC + BAR */
#define XHG_SYS_NETSEND 42          /* V0.50: send one frame via e1000 */
#define XHG_SYS_NETRECV 43         /* V0.51: poll one frame off the RX ring */
#define XHG_SYS_NR_MAX  XHG_SYS_NETRECV

/* signals: 1..4 have handler slots; anything else terminates */
#define XHG_SIG_MAX 4
/* V0.24: per-task pending-signal FIFO depth */
#define XHG_SIGQ_LEN 8

/* user grow window: ring-3 faults here map the 2MiB on demand (intr.c) */
#define USER_GROW_BASE  0x03400000ull
#define USER_GROW_END   0x04000000ull

/* console.c */
void console_init(void);
void console_putc(char c);
void console_puts(const char *s);
u64  console_write(const char *s, u64 len);
void console_clear(void);
void console_puthex(u64 v);
/* V0.13: framebuffer query for ring 3 — writes 4 u64s:
 * [0]=width [1]=height [2]=pitch bytes [3]=linear fb physical address.
 * The fb pages carry the user bit, so ring 3 draws there directly. */
void console_fb_info(u64 out[4]);

/* intr.c */
void intr_init(void);
int  keyboard_getchar(void);   /* blocking */
int  keyboard_poll(void);      /* non-blocking: -1 when empty */
void mouse_init(void);         /* PS/2 aux: IRQ12, stream mode */
u64  mouse_read(void);         /* packed event, resets accumulators */

/* shell.c */
void shell_run(void);

/* ledger.c — boot ledger self-clearing (ATA PIO, LBA 450) */
void ledger_clear(void);

/* syscall.c */
u64 xhg_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6);
void syscall_int_handler(u64 *frame);   /* int 0x80 gate entry */

/* heap.c */
void *kmalloc(u64 n);
void  kfree(void *p);
void  kmeminfo(void);

/* user.c / user_asm.S — ring 3 support */
void user_init(void);
void user_go(u64 entry, u64 stack);     /* iretq into ring 3 */
void user_go_argv(u64 entry, u64 rsp, u64 argc, u64 argv);
void user_exit_trampoline(void);        /* noreturn: EXIT unwind */
void user_rsp0_reset(void);             /* RSP0 back to the static top */
void pd_allow_user(int pd_index);       /* flip one 2MiB PDE to user */
extern u64 xhg_gdt[7];
extern u8  xhg_tss[104];                /* RSP0 lives at +4 (u32) */

/* task.c — dynamic task scheduler (V0.9) */
void tasks_go_argv(u64 entry, u64 rsp, u64 argc, u64 argv);
void tasks_start_argv(u64 entry, u64 rsp, u64 argc, u64 argv);
void tasks_go_bg_argv(u64 entry, u64 rsp, u64 argc, u64 argv);
void tasks_start_bg_argv(u64 entry, u64 rsp, u64 argc, u64 argv);
void tasks_resume(void);                /* noreturn: switch back to the bg task */
int  task_bg_active(void);              /* 1 while a background task runs */
void task_timer_tick(u64 *frame);       /* IRQ0 preemption hook */
void task_current_done(i64 code);       /* noreturn: current task died */
i64  task_fork(u64 *parent_frame);      /* clone caller into a free slot */
i64  task_wait(i64 pid);                /* reap a zombie child, pack pid+code */
i64  task_kill(i64 pid);                /* async terminate (XHG_SIGKILL) */
u64  task_brk(u64 req);                 /* user heap break in grow window */
u64  pipe_write(const u8 *buf, u64 len);
u64  pipe_read(u8 *buf, u64 len);
i64  pipe_new(void);                    /* V0.11: allocate pipe 1..3 */
i64  pipe_big(i64 cap_req);             /* V0.32: allocate pipe 4..7 */
i64  pipe_put(i64 id, const u8 *buf, u64 len);   /* -1 on a bad id */
i64  pipe_get(i64 id, u8 *buf, u64 len);         /* non-blocking; 0 = empty */
i64  pipe_del(i64 id);                  /* free pipe 1..3, wake readers */
i64  pipe_read_from(i64 id, u8 *buf, u64 len);   /* gate fast path */
i64  pipe_wopen(i64 id);                /* V0.44: attach a write end */
i64  pipe_wclose(i64 id);               /* V0.44: detach a write end */
int  pipe_write_open(i64 id);           /* V0.44: 0 = EOF on empty read */
int  task_current_id(void);
int  task_scheduler_active(void);

/* V0.10: user-space signal handlers (SIGNAL/SIGRET) */
i64  task_sigaction(i64 sig, u64 handler);  /* register (self, handler!=0) */
i64  task_signal(i64 pid, i64 sig);         /* raise; no handler = death */
void task_sigret(void);                     /* noreturn: leave the handler */

/* V0.11: alarm (delay 0 cancels) and priority (0..3, 3 highest) */
i64  task_alarm(i64 delay_ticks, i64 sig);
i64  task_nice(i64 prio);
i64  task_schedstat(u64 *out);   /* V0.25 */
i64  ata_read_sector(u32 lba, u8 *buf);      /* V0.27 */
i64  ata_write_sector(u32 lba, const u8 *buf); /* V0.27 */
i64  ata_read_sectors(u32 lba, u8 *buf, u32 n);   /* V0.46 */
i64  ata_write_sectors(u32 lba, const u8 *buf, u32 n); /* V0.46 */
void net_init(void);                            /* V0.49: probe the e1000 */
i64  net_info(u64 *out);                        /* V0.49: MAC + BAR */
i64  net_send(const u8 *buf, u32 len);          /* V0.50: TX ring send */
i64  net_recv(u8 *buf, u32 cap);                /* V0.51: RX ring poll */
i64  ramfs_mkdir(const char *path);          /* V0.26 */
i64  ramfs_list(const char *dir, void *buf, u64 max); /* V0.26 */

/* V0.10: blocking pipe read (PIPE_RB/PIPE_GB). Parks the caller with
 * an ERESTART frame when the pipe is empty; returns -1 if it cannot
 * block (nothing else to run). Noreturn on a successful park. */
i64  task_block_current(u64 *syscall_frame, int pipe_id);

/* ramfs.c — in-kernel ram filesystem (BSS-backed, lost on reboot) */
i64  ramfs_save(const char *name, const u8 *buf, u64 len);
i64  ramfs_load(const char *name, u8 *buf, u64 max);
i64  ramfs_del(const char *name);       /* V0.11: 0 on success, -1 */
void ramfs_ls(void);

/* elf.c — ELF64 executable loader for embedded ring-3 programs */
i64  elf_load(const u8 *img, u64 size, u64 *entry);

/* user_asm.S — context switch primitives */
void save_kernel_rsp(void);
void task_switch_asm(u64 ksp) __attribute__((noreturn));
void user_exit_trampoline(void) __attribute__((noreturn));

/* user_prog.S — embedded ring-3 programs */
extern const u8 user_prog_start[];      /* hello */
extern const u8 user_prog_end[];
extern const u8 user_fork_start[];      /* fork + pipe demo */
extern const u8 user_fork_end[];
extern const u8 user_crash_start[];     /* NULL-deref crash demo */
extern const u8 user_crash_end[];
extern const u8 user_grow_start[];      /* demand-paging demo */
extern const u8 user_grow_end[];
extern const u8 user_wait_start[];      /* fork + wait reaping demo */
extern const u8 user_wait_end[];
extern const u8 user_kill_start[];      /* fork + kill signal demo */
extern const u8 user_kill_end[];
extern const u8 user_brk_start[];       /* user-heap (brk) demo */
extern const u8 user_brk_end[];
extern const u8 user_bg_start[];        /* background-task demo */
extern const u8 user_bg_end[];
extern const u8 user_sig_start[];       /* signal-handler demo */
extern const u8 user_sig_end[];
extern const u8 user_pipeb_start[];     /* blocking-pipe-read demo */
extern const u8 user_pipeb_end[];
extern const u8 user_fs_start[];        /* ramfs demo */
extern const u8 user_fs_end[];
extern const u8 user_ping_start[];      /* V0.11: two-pipe ping/pong demo */
extern const u8 user_ping_end[];
extern const u8 user_alarm_start[];     /* V0.11: alarm demo */
extern const u8 user_alarm_end[];
extern const u8 user_prio_start[];      /* V0.11: priority demo */
extern const u8 user_prio_end[];
extern const u8 user_args_start[];      /* V0.11: argc/argv demo */
extern const u8 user_args_end[];
extern const u8 user_hotp_start[];      /* V0.12: HOTP-TurboX demo */
extern const u8 user_hotp_end[];

/* main.c */
extern volatile u64 xhg_ticks;
extern i32          xhg_exit_code;
void kmain(void);
