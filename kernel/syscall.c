/* XHG Turbo X V0.4 — native XHG64 system calls (lingguang rewrite).
 * Deliberately not Linux numbers: this tree has no compatibility layer.
 */
#include "xhg.h"

u64 xhg_syscall(u64 nr, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5, u64 a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;

    switch (nr) {
    case XHG_SYS_EXIT:
        xhg_exit_code = (i32)a1;
        for (;;)
            asm volatile("hlt");
        return XHG_OK;
    case XHG_SYS_WRITE:
        return console_write((const char *)a1, a2);
    case XHG_SYS_VERSION:
        return ((u64)XHG_VERSION_MAJOR << 32) | XHG_VERSION_MINOR;
    case XHG_SYS_YIELD:
        asm volatile("hlt");
        return XHG_OK;
    case XHG_SYS_TICKS:
        return xhg_ticks;
    default:
        return (u64)XHG_ENOSYS;
    }
}
