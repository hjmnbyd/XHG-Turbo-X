/* XHG Turbo X V0.7 — crash-isolation demo (lingguang rewrite).
 * Prints a line, then dereferences NULL. The #PF lands in the kernel's
 * exception handler, which sees a ring-3 frame (CS & 3 == 3), reports
 * the fault and unwinds the dead task instead of panicking the machine.
 */
typedef unsigned long u64;

static u64 syscall2(u64 nr, u64 a1, u64 a2)
{
    u64 ret;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a1), "S"(a2)
                 : "memory");
    return ret;
}

#define SYS_EXIT  1
#define SYS_WRITE 2

static const char msg[] = "crash: about to dereference NULL...\n";

void _start(void) __attribute__((section(".text.start")));
void _start(void)
{
    syscall2(SYS_WRITE, (u64)msg, sizeof(msg) - 1);

    /* volatile: without it -Os assumes p != NULL (UB) and deletes the load */
    u64 v = *(volatile u64 *)0;   /* #PF: page fault in ring 3 */
    (void)v;

    syscall2(SYS_EXIT, 0, 0);   /* never reached */
    for (;;)
        asm volatile("hlt");
}
