/* XHG Turbo X V0.8 — first ring-3 program (lingguang rewrite).
 * Linked at 0x02000000 by user/link.ld. Talks to the kernel through
 * int 0x80: RAX = syscall number, RDI/RSI = arguments, RAX = return.
 *   2 = WRITE(buf, len)   1 = EXIT(code)
 */
typedef unsigned long u64;

static const char msg[] =
    "hello from ring 3! XHG Turbo X V0.8 user program alive\n";

void _start(void) __attribute__((section(".text.start")));
void _start(void)
{
    u64 ret;

    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(2UL), "D"((u64)msg), "S"(sizeof(msg) - 1)
                 : "memory");
    (void)ret;

    asm volatile("int $0x80" :: "a"(1UL), "D"(42UL));
    for (;;) {
        asm volatile("hlt");
    }
}
