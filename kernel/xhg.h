/* XHG Turbo X — native 64-bit kernel public definitions.
 * V0.7: lingguang rewrite. On top of V0.6's kernel heap and ring 3:
 * a new PID syscall, ring-3 crash isolation (a faulting user task is
 * killed instead of panicking the machine), and a preemptive two-task
 * scheduler (kernel-stack-per-task, 15-tick quantum, iretq switch).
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
#define XHG_VERSION_MINOR 7
#define XHG_VERSION_STRING "XHG Turbo X V0.7"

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
#define XHG_SYS_NR_MAX  XHG_SYS_PID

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
extern u64 xhg_gdt[7];
extern u8  xhg_tss[104];                /* RSP0 lives at +4 (u32) */

/* task.c — preemptive two-task scheduler (V0.7) */
void tasks_go(u64 entry);               /* asm wrapper: park shell, launch */
void tasks_start(u64 entry);            /* build frames, iretq into task A */
void task_timer_tick(u64 *frame);       /* IRQ0 preemption hook */
void task_current_done(void);           /* noreturn: current task died */
int  task_current_id(void);
int  task_scheduler_active(void);

/* user_asm.S — context switch primitives */
void save_kernel_rsp(void);
void task_switch_asm(u64 ksp);          /* noreturn */

/* user_prog.S — embedded ring-3 programs */
extern const u8 user_prog_start[];      /* hello */
extern const u8 user_prog_end[];
extern const u8 user_two_start[];       /* two-task demo */
extern const u8 user_two_end[];
extern const u8 user_crash_start[];     /* NULL-deref crash demo */
extern const u8 user_crash_end[];

/* main.c */
extern volatile u64 xhg_ticks;
extern i32          xhg_exit_code;
void kmain(void);
