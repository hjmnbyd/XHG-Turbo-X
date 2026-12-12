/* XHG Turbo X V0.9 — embedded ring-3 programs (lingguang rewrite).
 * build.sh compiles the user/*.c demos into flat binaries and this
 * file glues them into the kernel image. The shell copies one of them
 * to 0x02000000 and iretq's into it:
 *   run hello    -> hello    (user_prog_start)
 *   run crash    -> crash    (user_crash_start)
 *   run grow     -> grow     (user_grow_start)
 *   run wait     -> waitdemo (user_wait_start)
 *   run kill     -> killdemo (user_kill_start)
 *   run brk      -> brkdemo  (user_brk_start)
 *   tasks        -> forkdemo (user_fork_start, forks a child itself)
 *   runbg        -> bgdemo   (user_bg_start)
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

.globl user_wait_start
user_wait_start:
    .incbin "build/user_waitdemo.bin"
.globl user_wait_end
user_wait_end:

.globl user_kill_start
user_kill_start:
    .incbin "build/user_killdemo.bin"
.globl user_kill_end
user_kill_end:

.globl user_brk_start
user_brk_start:
    .incbin "build/user_brkdemo.bin"
.globl user_brk_end
user_brk_end:

.globl user_bg_start
user_bg_start:
    .incbin "build/user_bgdemo.bin"
.globl user_bg_end
user_bg_end:
