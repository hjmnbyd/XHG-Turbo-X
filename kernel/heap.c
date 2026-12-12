/* XHG Turbo X V0.6 — kernel heap (lingguang rewrite).
 * First-fit allocator over the kernel window tail:
 *   [align16(__bss_end), 0x4500000)
 * All addresses are kernel-virtual; the stage2 fine page tables map the
 * whole kernel window [0x4000000, 0x4508000) onto the KASLR copy, so the
 * heap is usable no matter where the kernel physically landed.
 * Implicit block list in address order; kfree coalesces forward.
 * BSS is zeroed by stage2 before the kernel runs, so heap_head == 0
 * means "not initialized yet" and the first kmalloc carves the arena.
 */
#include "xhg.h"

#define HEAP_END   0x4500000ull
#define ALIGN16(x) (((x) + 15) & ~15ull)

struct block {
    u64 size;   /* payload bytes, header excluded */
    u64 used;
};

static struct block *heap_head;

static u64 heap_base(void)
{
    extern char __bss_end;
    return ALIGN16((u64)&__bss_end);
}

static struct block *block_next(struct block *b)
{
    return (struct block *)((char *)b + sizeof(struct block) + b->size);
}

static void heap_init(void)
{
    heap_head = (struct block *)heap_base();
    heap_head->size = HEAP_END - heap_base() - sizeof(struct block);
    heap_head->used = 0;
}

void *kmalloc(u64 n)
{
    if (heap_head == 0)
        heap_init();
    if (n == 0)
        n = 1;
    n = ALIGN16(n);

    for (struct block *b = heap_head;
         b < (struct block *)HEAP_END; b = block_next(b)) {
        if (b->used || b->size < n)
            continue;
        /* split off the tail when there is room for one more header */
        if (b->size >= n + sizeof(struct block) + 16) {
            struct block *tail =
                (struct block *)((char *)b + sizeof(struct block) + n);
            tail->size = b->size - n - sizeof(struct block);
            tail->used = 0;
            b->size = n;
        }
        b->used = 1;
        return (char *)b + sizeof(struct block);
    }
    return 0;   /* arena exhausted */
}

void kfree(void *p)
{
    if (p == 0 || heap_head == 0)
        return;
    struct block *b = (struct block *)((char *)p - sizeof(struct block));
    b->used = 0;

    /* one address-ordered pass merges every adjacent free pair */
    for (struct block *c = heap_head;
         c < (struct block *)HEAP_END; ) {
        struct block *nx = block_next(c);
        if (nx >= (struct block *)HEAP_END)
            break;
        if (!c->used && !nx->used)
            c->size += sizeof(struct block) + nx->size;
        else
            c = nx;
    }
}

static void put_u64(u64 v)
{
    char buf[21];
    int i = 20;
    buf[i] = 0;
    if (v == 0) {
        console_puts("0");
        return;
    }
    while (v) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    console_puts(&buf[i]);
}

void kmeminfo(void)
{
    u64 total = HEAP_END - heap_base() - sizeof(struct block);
    u64 used = 0, nblocks = 0, free = 0;

    if (heap_head == 0)
        heap_init();
    for (struct block *b = heap_head;
         b < (struct block *)HEAP_END; b = block_next(b)) {
        if (b->used) {
            used += b->size;
            nblocks++;
        } else {
            free += b->size;
        }
    }

    console_puts("heap: base ");
    console_puthex(heap_base());
    console_puts(" end ");
    console_puthex(HEAP_END);
    console_puts("\n");
    console_puts("  total ");
    put_u64(total);
    console_puts("  used ");
    put_u64(used);
    console_puts("  free ");
    put_u64(free);
    console_puts("\n");
    console_puts("  live allocations: ");
    put_u64(nblocks);
    console_puts("\n");
}
