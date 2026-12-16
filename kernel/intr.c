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

    /* V0.17: PS/2 aux mouse on IRQ12 (no-op without a device). */
    mouse_init();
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

/* ---- PS/2 mouse (V0.17): aux port, IRQ12, 3-byte packets ----
 * Stream mode, 1:1 scaling. The IRQ12 handler assembles packets and
 * accumulates signed deltas + button state; GETMOUSE drains the
 * accumulators atomically (V0.17). */
#define PS2_DATA 0x60
#define PS2_STAT 0x64
#define PS2_CMD  0x64

static void ps2_flush(void)
{
    for (int i = 0; i < 1000 && (inb(PS2_STAT) & 0x01); i++)
        inb(PS2_DATA);
}

static int ps2_wait_wr(void)          /* input buffer clear -> may write */
{
    for (int i = 0; i < 100000; i++)
        if (!(inb(PS2_STAT) & 0x02))
            return 1;
    return 0;
}

static int ps2_wait_rd(void)          /* output buffer full -> may read */
{
    for (int i = 0; i < 100000; i++)
        if (inb(PS2_STAT) & 0x01)
            return 1;
    return 0;
}

static void mouse_cmd(u8 b)
{
    if (!ps2_wait_wr()) return;
    outb(PS2_CMD, 0xD4);
    if (!ps2_wait_wr()) return;
    outb(PS2_DATA, b);
    ps2_wait_rd();
    inb(PS2_DATA);                               /* ack 0xFA */
}

void mouse_init(void)
{
    ps2_flush();
    if (!ps2_wait_wr()) return;
    outb(PS2_CMD, 0xA8);                         /* enable aux port */
    if (!ps2_wait_wr()) return;
    outb(PS2_CMD, 0x20);                         /* read config byte */
    if (!ps2_wait_rd()) return;
    u8 cfg = inb(PS2_DATA);
    cfg |= 0x02;                                 /* IRQ12 enable */
    cfg &= (u8)~0x20;                            /* mouse clock gate off */
    if (!ps2_wait_wr()) return;
    outb(PS2_CMD, 0x60);
    if (!ps2_wait_wr()) return;
    outb(PS2_DATA, cfg);
    mouse_cmd(0xF6);                             /* defaults: 1:1, stream */
    mouse_cmd(0xF4);                             /* enable data reporting */
}

static volatile u8  mbtn;
static volatile i64 mdx, mdy;
static volatile u8  mdirty;
static volatile u8  mphase;
static u8 mpkt[3];

u64 mouse_read(void)   /* bit7 event flag | buttons | dx<<8 | dy<<24 */
{
    u64 out;
    asm volatile("pushfq; cli" ::: "memory");
    out = (u64)((mbtn & 0x07) | (mdirty ? 0x80 : 0))
        | (((u64)(u16)(i16)mdx) << 8)
        | (((u64)(u16)(i16)mdy) << 24);
    mdx = 0; mdy = 0; mdirty = 0;
    asm volatile("popfq" ::: "memory");
    return out;
}

static void mouse_irq_byte(u8 d)
{
    if (mphase == 0 && !(d & 0x08))
        return;                                  /* resync on bit-3 */
    mpkt[mphase++] = d;
    if (mphase < 3)
        return;
    mphase = 0;
    mbtn = mpkt[0] & 0x07;
    mdirty = 1;
    i64 dx = (i64)(i8)mpkt[1];
    i64 dy = (i64)(i8)mpkt[2];
    if (mpkt[0] & 0x40) dx = 0;                  /* count overflow bits */
    if (mpkt[0] & 0x80) dy = 0;
    mdx += dx;
    mdy -= dy;   /* PS/2 +y count = screen UP; keep screen coords (+y down) */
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
    if (irq == 12) {
        u8 st = inb(0x64);
        if (st & 0x01)
            mouse_irq_byte(inb(0x60));
        outb(0xA0, 0x20);
        outb(0x20, 0x20);                        /* EOI slave + master */
        return;
    }
    /* other IRQs: EOI both controllers conservatively */
    outb(0xA0, 0x20);
    outb(0x20, 0x20);
}
