/* XHG Turbo X V0.6 — ring 3 support: GDT, TSS, user launch.
 * lingguang rewrite. Builds a fresh GDT with user segments and a TSS,
 * switches over (before the IDT is armed: interrupt gates use selector
 * 0x08, which is only 64-bit kernel code in THIS GDT), then user_go()
 * iretq's down to ring 3.
 *
 * Address map (all below the KASLR floor 0x4000000 — the boot stage
 * copies the kernel to a random P in [0x4000000, 0x7AF7000], so anything
 * at or above 64MB risks being trampled by the kernel copy):
 *   0x02000000  user program (shell 'run' copies it here)
 *   0x02400000  user stack top (grows down)
 *   0x3F00000   RSP0: kernel stack for ring3 -> ring0 transitions
 */
#include "xhg.h"

#define USER_CODE  0x02000000ull
#define USER_STACK 0x02400000ull
#define RSP0_TOP   0x3F00000ull

/* non-static: user_asm.S lgdt's this directly; task.c writes RSP0 (+4) */
u64 xhg_gdt[7];                 /* 0x38 bytes: null,kcode,kdata,udata,ucode,tss(16B) */
u8  xhg_tss[104] __attribute__((aligned(16)));

/* stage2's 1GB identity map uses 2MiB PDEs = 0x83 (P|RW|PS) — supervisor
 * only. Ring 3 would #PF (err 0x5) on its very first fetch. U/S is ANDed
 * across ALL paging levels, so the U bit must go on PML4[0] and PDPT[0]
 * too — the kernel window stays supervisor-only via its fine PDE/PTEs
 * (0x003), so this only opens the two PD entries we flip below.
 * PML4@0x1000, PDPT@0x2000, PD@0x3000, all identity-mapped. */
#define PD_BASE 0x3000ull

void pd_allow_user(int idx)
{
    volatile u64 *pml4 = (volatile u64 *)0x1000ull;
    volatile u64 *pdpt = (volatile u64 *)0x2000ull;
    volatile u64 *pd   = (volatile u64 *)PD_BASE;
    pml4[0] |= 0x4;                       /* U/S at the top level */
    pdpt[0] |= 0x4;                       /* U/S at the middle level */
    pd[idx] |= 0x4;                       /* U/S for this 2MiB page */
    asm volatile("mov %%cr3, %%rax; mov %%rax, %%cr3" ::: "rax");  /* flush */
}

void gdt_tss_load(void);        /* in user_asm.S */

void user_init(void)
{
    pd_allow_user(USER_CODE >> 21);       /* PD[16]: 0x02000000-0x02200000 */
    pd_allow_user(0x02200000ull >> 21);   /* PD[17]: 0x02200000-0x02400000 (A stack body: first push lands below the top) */
    pd_allow_user(USER_STACK >> 21);      /* PD[18]: 0x02400000-0x02600000 (A top / B stack body) */
    pd_allow_user(0x02600000ull >> 21);   /* PD[19]: 0x02600000-0x02800000 (B top) */

    xhg_gdt[0] = 0;
    xhg_gdt[1] = 0x00AF9A000000FFFFull;   /* 0x08: 64-bit kernel code */
    xhg_gdt[2] = 0x00CF92000000FFFFull;   /* 0x10: kernel data */
    xhg_gdt[3] = 0x00CFF2000000FFFFull;   /* 0x18: user data */
    xhg_gdt[4] = 0x00AFFA000000FFFFull;   /* 0x20: 64-bit user code */

    /* TSS descriptor at 0x28, 16 bytes (64-bit TSS, limit 103) */
    u64 base = (u64)xhg_tss;
    xhg_gdt[5] = 0x67ull
               | ((base & 0xFFFFFF) << 16)
               | (0x89ull << 40)                       /* present | 64-bit TSS */
               | (((base >> 24) & 0xFF) << 56);
    xhg_gdt[6] = base >> 32;

    *(u32 *)(xhg_tss + 4) = (u32)RSP0_TOP;             /* TSS.RSP0 */

    gdt_tss_load();
}

/* Reset RSP0 to the static top before a single-run launch: a previous
 * tasks session left it pointing at a (now freed) task kernel stack. */
void user_rsp0_reset(void)
{
    *(u32 *)(xhg_tss + 4) = (u32)RSP0_TOP;
}

/* user_go(entry, stack) lives in user_asm.S: saves the kernel RSP,
 * builds a ring-3 interrupt frame and iretq's into the user program. */
