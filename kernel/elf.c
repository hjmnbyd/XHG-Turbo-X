/* XHG Turbo X V0.10 — ELF64 executable loader (lingguang rewrite).
 * Parses a minimal ELF64 executable (little-endian, ET_EXEC, x86-64),
 * copies every PT_LOAD segment to its p_vaddr (zero-filling the
 * BSS tail) and reports e_entry. The shell embeds the demos as whole
 * .elf files now, so the entry point comes from the image itself
 * instead of the hardcoded 0x02000000.
 *
 * Deliberately no program headers beyond PT_LOAD, no dynamic linking,
 * no shared libraries: this tree has no compatibility layer.
 */
#include "xhg.h"

#define ELF_USER_BASE 0x02000000ull
#define ELF_USER_MAX  0x00400000ull   /* 4 MiB of user image space */

static u64 rd64(const u8 *p) { u64 v = 0; for (int i = 7; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static u32 rd32(const u8 *p) { u32 v = 0; for (int i = 3; i >= 0; i--) v = (v << 8) | p[i]; return v; }
static u16 rd16(const u8 *p) { u16 v = 0; for (int i = 1; i >= 0; i--) v = (v << 8) | p[i]; return v; }

i64 elf_load(const u8 *img, u64 size, u64 *entry)
{
    if (img == 0 || entry == 0 || size < 64)
        return -1;

    /* e_ident: 0x7F 'E' 'L' 'F', class 2 (64-bit), data 1 (LE) */
    if (img[0] != 0x7F || img[1] != 'E' || img[2] != 'L' || img[3] != 'F')
        return -1;
    if (img[4] != 2 || img[5] != 1)
        return -1;
    if (rd16(img + 16) != 2)        /* e_type: ET_EXEC */
        return -1;
    if (rd16(img + 18) != 62)       /* e_machine: x86-64 */
        return -1;

    u64 e_entry = rd64(img + 24);
    u64 e_phoff = rd64(img + 32);
    u16 e_phentsize = rd16(img + 54);
    u16 e_phnum     = rd16(img + 56);

    if (e_entry < ELF_USER_BASE || e_entry >= ELF_USER_BASE + ELF_USER_MAX)
        return -1;

    for (u16 i = 0; i < e_phnum; i++) {
        const u8 *ph = img + e_phoff + (u64)i * e_phentsize;
        if ((u64)(ph - img) + 48 > size)
            return -1;                       /* phdr out of bounds */

        if (rd32(ph + 0) != 1)               /* p_type: PT_LOAD only */
            continue;

        u64 p_offset = rd64(ph + 8);
        u64 p_vaddr  = rd64(ph + 16);
        u64 p_filesz = rd64(ph + 32);
        u64 p_memsz  = rd64(ph + 40);

        if (p_memsz < p_filesz)
            return -1;
        if (p_offset + p_filesz > size)
            return -1;                       /* segment out of bounds */
        if (p_vaddr < ELF_USER_BASE ||
            p_vaddr + p_memsz > ELF_USER_BASE + ELF_USER_MAX)
            return -1;                       /* outside the user window */

        u8 *dst = (u8 *)p_vaddr;
        for (u64 n = 0; n < p_filesz; n++)
            dst[n] = img[p_offset + n];
        for (u64 n = p_filesz; n < p_memsz; n++)
            dst[n] = 0;                      /* .bss tail */
    }

    *entry = e_entry;
    return 0;
}
