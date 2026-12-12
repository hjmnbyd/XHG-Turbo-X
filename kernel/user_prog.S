/* XHG Turbo X V0.7 — embedded ring-3 programs (lingguang rewrite).
 * build.sh compiles user/hello.c, user/two.c and user/crash.c into
 * flat binaries and this file glues all three into the kernel image.
 * The shell copies one of them to 0x02000000 and iretq's into it:
 *   run         -> hello    (user_prog_start)
 *   run crash   -> crash    (user_crash_start)
 *   tasks       -> two      (user_two_start, two instances)
 */
.section .rodata
.globl user_prog_start
user_prog_start:
    .incbin "build/user_prog.bin"
.globl user_prog_end
user_prog_end:

.globl user_two_start
user_two_start:
    .incbin "build/user_two.bin"
.globl user_two_end
user_two_end:

.globl user_crash_start
user_crash_start:
    .incbin "build/user_crash.bin"
.globl user_crash_end
user_crash_end:
