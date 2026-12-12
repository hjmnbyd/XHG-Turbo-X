/* XHG Turbo X user program link script — ring 3 home address.
 * 0x02000000 is below the KASLR floor (0x4000000) and inside the
 * boot stage's 1GB identity map. No .bss: keep the binary flat.
 */
ENTRY(_start)

SECTIONS
{
    . = 0x02000000;

    .text : { KEEP(*(.text.start)) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }

    /DISCARD/ : { *(.eh_frame*) *(.comment*) *(.note*) }
}
