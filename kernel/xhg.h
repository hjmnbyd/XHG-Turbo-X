/* XHG Turbo X — native 64-bit kernel public definitions.
 * V0.8: lingguang rewrite. On top of V0.7's preemptive two-task
 * scheduler: FORK (dynamic task creation with real stack cloning),
 * a global pipe (non-blocking read/write IPC), and demand paging for
 * the user grow window (ring-3 faults there map the 2MiB on the fly).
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
#define XHG_VERSION_MINOR 8
#define XHG_VERSION_STRING "XHG Turbo X V0.8"

/* Native XHG64 kernel result codes. Negative values are errors. */
typedef enum {
    XHG_OK     = 0,
    XHG_EINVAL = -1,
    XHG_EFAULT = -2,
    XHG_ENOSYS = -3,
    XHG_EPERM  = -4,
    XHG_ERANGE = -5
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
#define XHG_SYS_NR_MAX  XHG_SYS_PIPE_R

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

/* intr.c */
void intr_init(void);
int  keyboard_getchar(void);   /* blocking */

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
void user_exit_trampoline(void);        /* noreturn: EXIT unwind */
void user_rsp0_reset(void);             /* RSP0 back to the static top */
void pd_allow_user(int pd_index);       /* flip one 2MiB PDE to user */
extern u64 xhg_gdt[7];
extern u8  xhg_tss[104];                /* RSP0 lives at +4 (u32) */

/* task.c — dynamic task scheduler (V0.8) */
void tasks_go(u64 entry);               /* asm wrapper: park shell, launch */
void tasks_start(u64 entry);            /* build slot 0, iretq into it */
void task_timer_tick(u64 *frame);       /* IRQ0 preemption hook */
void task_current_done(void);           /* noreturn: current task died */
i64  task_fork(u64 *parent_frame);      /* clone caller into a free slot */
u64  pipe_write(const u8 *buf, u64 len);
u64  pipe_read(u8 *buf, u64 len);
int  task_current_id(void);
int  task_scheduler_active(void);

/* user_asm.S — context switch primitives */
void save_kernel_rsp(void);
void task_switch_asm(u64 ksp);          /* noreturn */

/* user_prog.S — embedded ring-3 programs */
extern const u8 user_prog_start[];      /* hello */
extern const u8 user_prog_end[];
extern const u8 user_fork_start[];      /* fork + pipe demo */
extern const u8 user_fork_end[];
extern const u8 user_crash_start[];     /* NULL-deref crash demo */
extern const u8 user_crash_end[];
extern const u8 user_grow_start[];      /* demand-paging demo */
extern const u8 user_grow_end[];

/* main.c */
extern volatile u64 xhg_ticks;
extern i32          xhg_exit_code;
void kmain(void);
