/* XHG Turbo X V0.11 — embedded ring-3 programs (lingguang rewrite).
 * build.sh compiles the user demos into ELF64 executables and
 * this file glues the whole images into the kernel. The shell runs
 * them through the ELF loader (kernel/elf.c): segments land at their
 * p_vaddr and the entry point comes from e_entry — no more flat
 * binaries and no hardcoded 0x02000000.
 *   run hello    -> hello    (user_prog_start)
 *   run crash    -> crash    (user_crash_start)
 *   run grow     -> grow     (user_grow_start)
 *   run brk      -> brkdemo  (user_brk_start)
 *   run fs       -> fsdemo   (user_fs_start)
 *   run args     -> argsdemo (user_args_start, prints argc/argv)
 *   tasks fork   -> forkdemo (user_fork_start, forks a child itself)
 *   tasks wait   -> waitdemo (user_wait_start)
 *   tasks kill   -> killdemo (user_kill_start)
 *   tasks sig    -> sigdemo  (user_sig_start)
 *   tasks pipeb  -> pipeb    (user_pipeb_start)
 *   tasks ping   -> pingpong (user_ping_start, two-pipe ping/pong)
 *   tasks alarm  -> alarmdemo(user_alarm_start, ALARM fires a handler)
 *   tasks prio   -> priodemo (user_prio_start, NICE ordering)
 *   runbg        -> bgdemo   (user_bg_start)
 */
.section .rodata
.globl user_prog_start
user_prog_start:
    .incbin "build/user/hello.elf"
.globl user_prog_end
user_prog_end:

.globl user_fork_start
user_fork_start:
    .incbin "build/user/forkdemo.elf"
.globl user_fork_end
user_fork_end:

.globl user_crash_start
user_crash_start:
    .incbin "build/user/crash.elf"
.globl user_crash_end
user_crash_end:

.globl user_grow_start
user_grow_start:
    .incbin "build/user/grow.elf"
.globl user_grow_end
user_grow_end:

.globl user_wait_start
user_wait_start:
    .incbin "build/user/waitdemo.elf"
.globl user_wait_end
user_wait_end:

.globl user_kill_start
user_kill_start:
    .incbin "build/user/killdemo.elf"
.globl user_kill_end
user_kill_end:

.globl user_brk_start
user_brk_start:
    .incbin "build/user/brkdemo.elf"
.globl user_brk_end
user_brk_end:

.globl user_bg_start
user_bg_start:
    .incbin "build/user/bgdemo.elf"
.globl user_bg_end
user_bg_end:

.globl user_sig_start
user_sig_start:
    .incbin "build/user/sigdemo.elf"
.globl user_sig_end
user_sig_end:

.globl user_pipeb_start
user_pipeb_start:
    .incbin "build/user/pipeb.elf"
.globl user_pipeb_end
user_pipeb_end:

.globl user_schedstat_start
user_schedstat_start:
    .incbin "build/user/schedstat.elf"
.globl user_schedstat_end
user_schedstat_end:

.globl user_fsdir_start
user_fsdir_start:
    .incbin "build/user/fsdir.elf"
.globl user_fsdir_end
user_fsdir_end:

.globl user_disk_start
user_disk_start:
    .incbin "build/user/disk.elf"
.globl user_disk_end
user_disk_end:

.globl user_dfs_start
user_dfs_start:
    .incbin "build/user/dfs.elf"
.globl user_dfs_end
user_dfs_end:

.globl user_sigq_start
user_sigq_start:
    .incbin "build/user/sigq.elf"
.globl user_sigq_end
user_sigq_end:

.globl user_pipewb_start
user_pipewb_start:
    .incbin "build/user/pipewb.elf"
.globl user_pipewb_end
user_pipewb_end:

.globl user_fs_start
user_fs_start:
    .incbin "build/user/fsdemo.elf"
.globl user_fs_end
user_fs_end:

.globl user_ping_start
user_ping_start:
    .incbin "build/user/pingpong.elf"
.globl user_ping_end
user_ping_end:

.globl user_alarm_start
user_alarm_start:
    .incbin "build/user/alarmdemo.elf"
.globl user_alarm_end
user_alarm_end:

.globl user_prio_start
user_prio_start:
    .incbin "build/user/priodemo.elf"
.globl user_prio_end
user_prio_end:

.globl user_args_start
user_args_start:
    .incbin "build/user/argsdemo.elf"
.globl user_args_end
user_args_end:

.globl user_hotp_start
user_hotp_start:
    .incbin "build/user/hotpdemo.elf"
.globl user_hotp_end
user_hotp_end:

.globl user_gfx_start
user_gfx_start:
    .incbin "build/user/gfxdemo.elf"
.globl user_gfx_end
user_gfx_end:

.globl user_notes_start
user_notes_start:
    .incbin "build/user/notes.elf"
.globl user_notes_end
user_notes_end:

.globl user_bigpipe_start
user_bigpipe_start:
    .incbin "build/user/bigpipe.elf"
.globl user_bigpipe_end
user_bigpipe_end:

.globl user_bigfile_start
user_bigfile_start:
    .incbin "build/user/bigfile.elf"
.globl user_bigfile_end
user_bigfile_end:
.globl user_dirs_start
user_dirs_start:
    .incbin "build/user/dirs.elf"
.globl user_dirs_end
user_dirs_end:
.globl user_rename_start
user_rename_start:
    .incbin "build/user/rename.elf"
.globl user_rename_end
user_rename_end:
.globl user_append_start
user_append_start:
    .incbin "build/user/append.elf"
.globl user_append_end
user_append_end:
.globl user_write_start
user_write_start:
    .incbin "build/user/write.elf"
.globl user_write_end
user_write_end:

.globl user_trunc_start
user_trunc_start:
    .incbin "build/user/trunc.elf"
.globl user_trunc_end
user_trunc_end:

.globl user_ed_start
user_ed_start:
    .incbin "build/user/ed.elf"
.globl user_ed_end
user_ed_end:

.globl user_wc_start
user_wc_start:
    .incbin "build/user/wc.elf"
.globl user_wc_end
user_wc_end:

.globl user_report_start
user_report_start:
    .incbin "build/user/report.elf"
.globl user_report_end
user_report_end:

.globl user_eofpipe_start
user_eofpipe_start:
    .incbin "build/user/eofpipe.elf"
.globl user_eofpipe_end
user_eofpipe_end:

.globl user_bench_start
user_bench_start:
    .incbin "build/user/bench.elf"
.globl user_bench_end
user_bench_end:

.globl user_nic_start
user_nic_start:
    .incbin "build/user/nic.elf"
.globl user_nic_end
user_nic_end:
