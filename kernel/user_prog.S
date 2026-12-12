/* XHG Turbo X V0.8 — embedded ring-3 programs (lingguang rewrite).
 * build.sh compiles the user/*.c demos into flat binaries and this
 * file glues them into the kernel image. The shell copies one of them
 * to 0x02000000 and iretq's into it:
 *   run         -> hello    (user_prog_start)
 *   run crash   -> crash    (user_crash_start)
 *   run grow    -> grow     (user_grow_start)
 *   tasks       -> forkdemo (user_fork_start, forks a child itself)
 */
.section .rodata
.globl user_prog_start
user_prog_start:
    .incbin "build/user_prog.bin"
.globl user_prog_end
user_prog_end:

.globl user_fork_start
user_fork_start:
    .incbin "build/user_forkdemo.bin"
.globl user_fork_end
user_fork_end:

.globl user_crash_start
user_crash_start:
    .incbin "build/user_crash.bin"
.globl user_crash_end
user_crash_end:

.globl user_grow_start
user_grow_start:
    .incbin "build/user_grow.bin"
.globl user_grow_end
user_grow_end:
