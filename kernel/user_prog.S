/* XHG Turbo X V0.6 — embedded ring-3 program (lingguang rewrite).
 * user/hello.c is built by build.sh into build/user_prog.bin and glued
 * into the kernel image here. The shell 'run' command copies it to
 * 0x02000000 and iretq's into it.
 */
.section .rodata
.globl user_prog_start
user_prog_start:
    .incbin "build/user_prog.bin"
.globl user_prog_end
user_prog_end:
