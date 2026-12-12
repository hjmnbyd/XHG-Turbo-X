/* XHG Turbo X V0.5 — kernel main entry (lingguang rewrite). */
#include "xhg.h"

volatile u64 xhg_ticks = 0;
i32          xhg_exit_code = 0;

static void print_boot_info(void)
{
    console_puts(XHG_VERSION_STRING);
    console_puts(" (lingguang rewrite)\n");
    console_puts("Native 64-bit long-mode kernel, self-lit console: serial + VBE framebuffer\n");
    console_puts("ABI: XHG64 native system calls; Linux compatibility layer disabled\n");
    console_puts("Now with real interrupts: PIT clock + PS/2 keyboard + interactive shell\n");
}

void kmain(void)
{
    console_init();
    print_boot_info();
    ledger_clear();
    intr_init();
    asm volatile("sti");

    shell_run();
}
