/* XHG Turbo X V0.11 — kernel main entry (lingguang rewrite). */
#include "xhg.h"

volatile u64 xhg_ticks = 0;
i32          xhg_exit_code = 0;

static void print_boot_info(void)
{
    console_puts(XHG_VERSION_STRING);
    console_puts(" (lingguang rewrite)\n");
    console_puts("Native 64-bit long-mode kernel, self-lit console: serial + VBE framebuffer\n");
    console_puts("ABI: XHG64 native system calls; Linux compatibility layer disabled\n");
    console_puts("Now with: disk filesystem on the ATA block device + ramfs dirs + WM\n");
}

void kmain(void)
{
    console_init();
    print_boot_info();
    ledger_clear();

    /* user_init() switches to the V0.6 GDT (0x08 = 64-bit kernel code)
     * and arms the TSS. It MUST run before intr_init(): the IDT gates
     * use selector 0x08, which is only kernel code in the new GDT. */
    user_init();
    intr_init();
    asm volatile("sti");

    /* V0.49: probe the e1000 (needs console_init's fb PD in place) */
    net_init();

    shell_run();
}
