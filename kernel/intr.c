/* XHG Turbo X V0.5 — interrupts: IDT, PIC, PIT clock, PS/2 keyboard.
 * lingguang rewrite. Exceptions panic to serial+screen and halt; IRQ0
 * ticks the kernel clock, IRQ1 feeds the keyboard ring buffer.
 */
#include "xhg.h"

static inline void outb(u16 p, u8 v){ asm volatile("outb %0,%1"::"a"(v),"Nd"(p)); }
static inline void outw(u16 p, u16 v){ asm volatile("outw %0,%1"::"a"(v),"Nd"(p)); }
static inline u8   inb(u16 p){ u8 v; asm volatile("inb %1,%0":"=a"(v):"Nd"(p)); return v; }

/* ---- IDT ---- */
struct idt_entry {
    u16 offset_low;
    u16 selector;
    u8  ist;
    u8  access;
    u16 offset_mid;
    u32 offset_high;
    u32 reserved;
} __attribute__((packed));

static struct idt_entry idt[256];

static void idt_set(int vec, void *stub, u16 selector, u8 access)
{
    u64 a = (u64)stub;
    idt[vec].offset_low  = (u16)a;
    idt[vec].selector    = selector;
    idt[vec].ist         = 0;
    idt[vec].access      = access;
    idt[vec].offset_mid  = (u16)(a >> 16);
    idt[vec].offset_high = (u32)(a >> 32);
    idt[vec].reserved    = 0;
}

extern const void *intr_stub_table[256];
extern const void syscall_stub;

void intr_init(void)
{
    /* Selector 0x08 = 64-bit kernel code in the V0.6 GDT (user.c).
     * The old 0x18 is user data there — never point gates at it. */
    for (int i = 0; i < 256; i++)
        idt_set(i, (void *)intr_stub_table[i], 0x08, 0x8E);

    /* 0x80: the syscall gate — DPL3 so ring 3 can int $0x80. */
    idt_set(0x80, (void *)&syscall_stub, 0x08, 0xEE);

    struct { u16 limit; u64 base; } __attribute__((packed)) idtr = {
        sizeof(idt) - 1, (u64)idt
    };
    asm volatile("lidt %0" :: "m"(idtr));

    /* Remap the PIC: master 0x20-0x27, slave 0x28-0x2F, all unmasked. */
    outb(0x20, 0x11); outb(0xA0, 0x11);
    outb(0x21, 0x20); outb(0xA1, 0x28);
    outb(0x21, 0x04); outb(0xA1, 0x02);
    outb(0x21, 0x01); outb(0xA1, 0x01);
    outb(0x21, 0x00); outb(0xA1, 0x00);

    /* PIT: channel 0, rate generator, ~100 Hz. */
    outb(0x43, 0x36);
    outb(0x40, 11932 & 0xFF);
    outb(0x40, 11932 >> 8);
}

/* ---- panic / crash / demand-paging path ----
 * Exception frame layout (see intr_asm.S): the stub pushes the vector
 * LAST, so it sits at frame[0]; GPRs occupy frame[1..15] (r15..rax),
 * then frame[16]=err code, frame[17]=RIP, frame[18]=CS.
 *
 * V0.7 crash isolation: a faulting RING-3 frame no longer panics the
 * machine. The kernel reports the fault, marks the exit code and lets
 * the task layer unwind the dead task (switch to the next one, or
 * trampoline back to the shell). Kernel faults still halt.
 *
 * V0.8 demand paging: a ring-3 #PF whose CR2 falls inside the user
 * grow window just flips the covering 2MiB PDE to user and returns —
 * the stub resumes the faulting instruction. Faults elsewhere still
 * kill the task. */
void intr_exc_handler(u64 *frame)
{
    if ((frame[18] & 3) == 3) {
        if (frame[0] == 14) {                     /* #PF */
            u64 cr2;
            asm volatile("mov %%cr2, %0" : "=r"(cr2));
            if (cr2 >= USER_GROW_BASE && cr2 < USER_GROW_END) {
                pd_allow_user((int)(cr2 >> 21));  /* map on demand */
                return;                           /* retry the instruction */
            }
        }

        console_puts("\n*** ring-3 crash: exception ");
        console_puthex(frame[0]);
        console_puts(" err ");
        console_puthex(frame[16]);
        console_puts(" at RIP ");
        console_puthex(frame[17]);
        console_puts(" - task killed, kernel survives\n");
        xhg_exit_code = -1;
        task_current_done(-1);             /* noreturn: zombie, code -1 */
    }

    console_puts("\n*** PANIC: exception ");
    console_puthex(frame[0]);
    console_puts(" err ");
    console_puthex(frame[16]);
    console_puts(" at RIP ");
    console_puthex(frame[17]);
    console_puts(" - system halted\n");
    for (;;)
        asm volatile("cli; hlt");
}

/* ---- keyboard: set-1 scancodes -> ASCII, ring buffer ---- */
#define KBD_BUF 256
static volatile u8  kbd_buf[KBD_BUF];
static volatile u32 kbd_head, kbd_tail;

static const char scan2ascii[128] = {
    0, 0, '1','2','3','4','5','6','7','8','9','0','-','=','\b','\t',
    'q','w','e','r','t','y','u','i','o','p','[',']','\n', 0,
    'a','s','d','f','g','h','j','k','l',';','\'','`', 0, '\\',
    'z','x','c','v','b','n','m',',','.','/', 0, '*', 0, ' ', 0,
};

static int kbd_poll(void)
{
    if (kbd_head == kbd_tail)
        return -1;
    u8 c = kbd_buf[kbd_tail];
    kbd_tail = (kbd_tail + 1) % KBD_BUF;
    return c;
}

int keyboard_getchar(void)   /* blocking */
{
    int c;
    for (;;) {
        asm volatile("sti; hlt; cli");
        c = kbd_poll();
        if (c >= 0)
            return c;
    }
}

int keyboard_poll(void)      /* non-blocking: -1 when the buffer is empty */
{
    return kbd_poll();
}

/* ---- IRQ dispatch ---- */
void intr_irq_handler(u64 *frame)
{
    u64 irq = frame[0];
    if (irq == 0) {
        xhg_ticks++;
        outb(0x20, 0x20);
        /* V0.7: preemption hook — after the EOI, the scheduler may
         * switch away and never come back through this frame. */
        task_timer_tick(frame);
        return;
    }
    if (irq == 1) {
        u8 st = inb(0x64);
        if (st & 0x01) {
            u8 sc = inb(0x60);
            if (!(sc & 0x80)) {          /* make code only */
                char c = (sc < 128) ? scan2ascii[sc] : 0;
                if (c) {
                    u32 next = (kbd_head + 1) % KBD_BUF;
                    if (next != kbd_tail) {
                        kbd_buf[kbd_head] = (u8)c;
                        kbd_head = next;
                    }
                }
            }
        }
        outb(0x20, 0x20);
        return;
    }
    /* other IRQs: EOI both controllers conservatively */
    outb(0xA0, 0x20);
    outb(0x20, 0x20);
}
