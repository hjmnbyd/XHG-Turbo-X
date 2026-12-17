# XHG Turbo X

64 位自研内核（原生 XHG64 ABI，不带 Linux 兼容层）。当前版本 **V0.20**。

## V0.20 亮点

- 窗口最大化/还原：按 `M` 把当前选中窗口在自身矩形和整个桌面
  (0,0,1024,744) 之间来回切换，每个窗口各自保存原矩形，再按一次原样还原。
- 最大化状态下 WASD 移动和标题栏拖拽均被忽略（抓取仍会置焦）；满屏
  标题栏右上角仍有关闭钮，可直接关闭。
- 验收：29/29 全绿（17 项像素断言 + q 退出 + 11 项回归），串口零复位/
  异常/内核崩溃。

## V0.19 亮点

- 动态窗口集：窗口管理演示不再是固定三窗的舞台。
- 关闭钮：点窗口标题栏的 X 即可关掉该窗，焦点交给最上层的存活窗口。
- 新建：按 `N` 在级联位置开一个新窗，配色轮换、自动置焦，标题为
  WINDOW N。
- 存活槽位表：窗口住在固定槽位（`alive[]` 标记），标题指针永不挪窝；
  TAB 只在存活槽位间轮转。
- 验收：27/27 全绿（16 项像素断言 + 11 项回归），串口零复位/异常/
  内核崩溃。

## V0.18 亮点

- 用户态窗口管理演示的标题栏拖拽：左键按下时自顶向下命中标题栏，
  命中即置焦置顶并抓取（记住光标相对窗口的偏移），按住移动窗口跟随
  （限制在任务栏上方的桌面范围内），松手落定。
- 验收：26/26 像素+回归断言全绿（抓取置焦置顶、跟手到新位置、旧位
  清除、松手保持），零意外复位。

## V0.17 亮点

- PS/2 辅口鼠标驱动（IRQ12）：三字节包组装，带同步位失步重同步与
  溢出防护，dy 换算为屏幕坐标（QEMU 实测：+y 计数 = 屏幕向上）。
- 新系统调用 `GETMOUSE=29`：返回打包事件（事件位 | 按键 | dx16 | dy16）。
- gfxdemo 升级为十字光标演示：青色十字，左键按住变红，WASD+TAB+q
  原样保留。
- 验收：23/23 像素+回归断言全绿，零意外复位。

## V0.16 亮点

- `GETKEY=28` 系统调用：把键盘输入开放给环 3 用户态。
- gfxdemo 变成键盘驱动的窗口管理雏形：TAB 轮换焦点（黄框 + 置顶），
  W/A/S/D 以 16 像素步进移动选中窗口，Q 以退出码 42 退出。
- 验收：11/11 回归 + 12/12 像素断言全绿，零意外复位。

## V0.15 亮点

- 用户态图形库新增裁剪区 + 窗口原语：`win_draw` 绘制窗口外观（投影
  阴影、边框、标题栏、关闭钮），客户区自动裁剪，支持叠放次序、出屏
  夹边，附任务栏演示。
- 验收：11/11 回归全绿，14/14 像素检查全过，零意外复位。

## V0.14 亮点

- 用户态图形库 `user/gfx.h`：单头文件即可用，封装 FBINFO 初始化与
  `put_px` / `fill_rect` / `draw_rect` / `hline` / `vline`，Bresenham
  直线、圆、实心圆一应俱全。
- 完整 ASCII 字库：95 个可打印字符（0x20-0x7E），公共领域 5x7 点阵，
  列式存储（LSB=顶行）；`draw_char` / `draw_text` 支持任意整数倍缩放，
  `gfxdemo` 自带字库样张。

## V0.13 亮点

- `FBINFO=27` 系统调用：一次取回宽、高、pitch、帧缓冲物理地址四个
  u64，用户程序不再硬编码屏幕参数。
- 帧缓冲页表加用户位：PD 和 PDPT 两层都要置 U/S，ring 3 才能直写显存。
- `user/gfxdemo.c` 直写帧缓冲演示：渐变背景、8 色条、Bresenham 线、
  圆、虚线框、5x7 字、弹跳动画，`run gfx` 一键观看；screendump 像素级
  比对通过。

## V0.12 亮点

- HOTP 用户态 demo（`user/hotpdemo.c`，自包含 freestanding）：
  XHG-Hash-256 + HMAC-TurboX + RFC 4226 动态截断，
  `code(n) = truncate(HMAC(K, u64be(n))) mod 10^6`，计数器取
  `XHG_SYS_TICKS/100`，注册为 `run hotp`。
- 实机三码与 `xhgturbox.py` 原版逐位一致。

## V0.11 亮点

- 多管道：管道表扩成 4 条独立环形缓冲（`struct pipe`，各 256 字节），
  pipe 0 是旧的全局管道（恒有效），1..3 由 `XHG_SYS_PIPE_NEW=19` 分配、
  `PIPE_DEL=23` 释放（唤醒该管道上的阻塞者，重试得 -1）。`PIPE_PUT=20` /
  `PIPE_GET=21` 非阻塞读写，`PIPE_GB=22` 阻塞读（在 int 门处理，空且有效
  则按管道号 park，写只唤醒对应管道的读者）。task 结构的 blocked 改为
  `blocked_pipe`（-1 = 未阻塞）。`tasks ping` 演示：父子两条管道 3 轮
  ping/pong 双向阻塞读，子退 7、父收尸后退 42。
- ramfs 扩容：16 文件 × 1024 字节（原 8×512），新增 `XHG_SYS_FDEL=24`
  按名删除。`run fs` 演示删除后列表只剩 1 文件、FLOAD 得 -1。
- 程序参数：启动 ABI 改为 RDI=argc、RSI=argv。shell 在用户栈顶
  0x02400000 建 `[argc][argv0..N][NULL][strings]` 参数块（16 对齐），
  `user_go_argv` / `tasks_go_argv` / `tasks_go_bg_argv` 传参发射；
  `run`/`tasks`/`runbg` 全部改走 argv 版（argv[0]=程序名，命令行其余
  单词为额外参数）。`run args hello world 42` 演示：argc=4 逐个打印。
- ALARM 定时信号：`XHG_SYS_ALARM=25`（delay_ticks, sig）武装一次性闹钟，
  delay 0 取消；到点后在目标的 ring-3 tick 按信号投递（有 handler 变
  pending，无 handler 直接终止）。`tasks alarm` 演示：50 tick 后
  handler 在忙等中触发打印，退 42。
- 任务优先级：`XHG_SYS_NICE=26` 设 prio 0..3（3 最高），fork 继承父
  优先级。pick_next 改为取最高优先级可运行任务（同优先级按槽位序轮
  转），时钟 tick 只在候选者优先级 ≥ 当前任务时抢占；tasks_resume 也
  选最高优先级存活任务。`tasks prio` 演示：prio 3 的 B 独占跑完（退
  90）才轮到 prio 1 的 A（退 60），父按 pid 定向收尸验证顺序，退 42。
- 新系统调用汇总：19 PIPE_NEW、20 PIPE_PUT、21 PIPE_GET、22 PIPE_GB、
  23 PIPE_DEL、24 FDEL、25 ALARM、26 NICE（NR_MAX=26）。

## V0.10 亮点

- 用户态信号 handler：`XHG_SYS_SIGNAL=13`（第三参非 0 注册 handler、
  为 0 投递信号）+ `XHG_SYS_SIGRET=14`。投递发生在目标的下一个 ring 3
  时钟 tick：内核把整个陷阱帧存进 task 结构，改 RIP=handler、RDI=信号
  号、RSP 下移 128 字节对齐；handler 干完活调 SIGRET，内核原帧奉还，
  被打断的代码毫无察觉。信号 1..4 有 handler 槽位，无 handler 的信号
  直接终止任务（同 KILL，退出码 -2）。`in_handler` 防嵌套投递。
  `tasks sig` 演示：自投 3 轮信号，handler 打印后 SIGRET，退出 42。
- 阻塞读管道：`XHG_SYS_PIPE_RB=15`。管道空且还有别的任务可跑时，内核
  把 syscall 帧重建成 IRQ 帧 park 到任务内核栈（RAX=ERESTART=-16），
  `pick_next` 跳过阻塞任务；`pipe_write` 唤醒全部阻塞读者，各任务恢复
  后重试 syscall 拿到数据。用户侧包装循环重试 -16。`tasks pipeb` 演示：
  子阻塞→父写→子读到 10 字节退出 7，父收尸退出 42。
- ramfs 雏形：内核 BSS 里的 8 文件玩具文件系统（名 12 字节、内容 512
  字节，重启即失）。`FSAVE=16` / `FLOAD=17` / `FLS=18`，`run fs` 演示：
  存取校验、二次保存、内核直接打印列表。
- ELF 加载器：`kernel/elf.c` 解析 ELF64（ET_EXEC / x86-64），按 phdr 把
  PT_LOAD 段拷到 p_vaddr 并清零 BSS 尾巴，入口取自 e_entry——所有内嵌
  用户程序从 flat binary 透明切换为整只 .elf（build.sh 删 objcopy），
  shell 的 `run`/`tasks`/`runbg` 全部走新加载器。
- 修一个真 bug：阻塞帧最初 park 在 `ksp_top-256`，正好踩中 syscall
  处理链自己的 C 局部变量（活栈），iretq 恢复时 #GP——park 位置下沉到
  `ksp_top-1024`（活栈顶部约 300 字节，switch_to 以下永不返回）。

## V0.9 亮点

- WAIT 收尸：任务退出不再直接清槽，而是变僵尸（内核栈即刻归还堆、
  退出码保留，槽位占住）。`XHG_SYS_WAIT=10` 由父任务收尸，返回值高
  32 位是子 id、低 32 位是退出码；父退出时自动收养孤儿并收掉先走的
  僵尸子任务。`tasks wait` 演示：子退出 123，父收尸打印。
- KILL 信号：`XHG_SYS_KILL=11` 异步终止——目标在下一个 ring 3 时钟
  tick 被处决（内核态永不打断），退出码 -2（signaled），父 WAIT 可见。
  `tasks kill` 演示：杀掉死循环子任务并收尸。
- BRK 用户堆：`XHG_SYS_BRK=12` 在增长窗口 [0x03400000, 0x04000000)
  维护 break，新页经缺页按需分配落地。`run brk` 演示：查询、扩张、
  写读校验。
- shell 后台任务：`runbg` 把 bg 演示作为真 ring 3 任务发射，时钟 tick
  每个时间片把 CPU 交回 shell 轮询循环（提示符变 `xhg(bg)>`），用户
  可以边跑边敲 `jobs`/`meminfo`/`echo`；任务退出自动回前台。
- 修两个真 bug：①`pick_next` 循环上界写成 `<=`，单任务时选中自己，
  后台模式永远轮不到 shell；②`YIELD` 在 IF=0 下执行 `hlt` 永远睡死
  （中断门关中断），改为 `sti; hlt; cli`。

## V0.8 亮点

- fork 式动态任务：syscall `XHG_SYS_FORK=7` 克隆调用者的陷阱帧到空闲槽位
  （子 RAX=0、父 RAX=子 id），并把父任务整个 2MiB 用户栈区域按 8 字节复制
  过去（RSP 按区域差偏移）——同一 RIP、各自独立栈。任务表扩到 8 槽
  （TASK_MAX=8），槽位 i 的用户栈顶 = 0x02400000 + i*0x200000；`tasks_start`
  只建槽位 0，其余任务由程序自己 fork。
- 任务栈生命周期：任务退出即 `kfree` 内核栈（`retire_current`，单核 IF=0
  下安全），`meminfo` 可见用量回落，槽位经 `ksp_top==0` 标记复用。
- 管道 IPC：syscall `XHG_SYS_PIPE_W=8` / `PIPE_R=9`，全局 256 字节环形
  缓冲，非阻塞读写；原子性靠 syscall IF=0 + 抢占只发生在 ring 3。
- 缺页按需分配：ring 3 #PF 且 CR2 落在增长窗口
  `[USER_GROW_BASE=0x03400000, USER_GROW_END=0x04000000)` 时，内核直接
  `pd_allow_user(cr2>>21)` 后返回重试指令；窗口外故障照旧杀任务。
  `run grow` 现场演示：写 0x03800000 触发 #PF → 内核补映射 → 读回校验。
- shell：`run grow` 新命令；`tasks` 换成 fork+pipe 演示（父 fork 后写管道
  退出 42，子轮询读到后打印退出 7）。

## V0.7 亮点

- 抢占式双任务调度：`kernel/task.c` 固定 2 任务表，每任务独立内核栈
  （真实 `kmalloc(8192)`，故意不释放，`meminfo` 可见 2x8KB）+ 独立用户栈
  （A=0x02400000 / B=0x02600000）。任务以合成 IRQ 帧出生（RDI=任务 id），
  `task_switch_asm` 一次 `iretq` 直落 ring 3。
- 抢占：IRQ0 时钟（100Hz）在 EOI 之后调 `task_timer_tick`，只抢 ring 3
  现场（CS&3==3），15 tick（~150ms）时间片轮转；内核态永不被抢。
- Ring 3 崩溃隔离：异常处理检查帧内 CS，来自 ring 3 的故障打印
  「task killed, kernel survives」并回收任务（切下一个或回 shell），
  退出码 -1；内核态故障维持 panic 停机。`run crash` 可现场演示。
- 新 syscall：`XHG_SYS_PID=6`（当前任务 id，调度器外返回 0）。
- shell 新命令：`tasks`（双任务演示，[A]/[B] 交错输出后双双退出）、
  `run crash`。
- 修掉两个真 bug：①用户栈向下增长，栈顶 0x02400000 的首次压栈落在
  PD[17]（0x02200000-0x02400000），V0.6 漏开 U/S——hello 从不压栈所以
  没暴露；②EXIT trampoline 返回到 `tasks_start` 中间会重放启动、iretq
  读到被异常帧覆盖的合成帧（#GP）——新增 `tasks_go` 汇编包装，让
  trampoline 直接回 `cmd_tasks`。
- 用户程序内联汇编补 `"memory"` clobber：内核会经 syscall 读用户缓冲，
  编译器不得把缓冲区写入沉到系统调用之后（实测 `[A] ` 前缀被优化成 NUL）。

## V0.6 亮点

- 内核堆：`kmalloc/kfree`（首次适配 + 空闲合并），堆区 `[align16(__bss_end),
  0x4500000)`，`meminfo` 命令实时查看用量；shell 行缓冲是真用户。
- shell 分词：空格切 `argc/argv`，`echo` 按参数拼接；新增 `meminfo`、`run`。
- Ring 3 全套：内核自建 GDT（0x08 内核码 / 0x10 内核数据 / 0x18 用户数据 /
  0x20 用户码 / 0x28 TSS）+ TSS（RSP0=0x3F00000）+ IDT 0x80 号 DPL3 门 +
  专用 syscall 桩（无向量压栈帧）+ EXIT 栈切换回 shell。
- 首个用户程序：`user/hello.c` 链接在 0x02000000，`int 0x80` 打印后以
  退出码 42 返回；`run` 命令把内嵌程序拷到用户地址后 `iretq` 进 ring 3。
- 页表权限补课：U/S 位在 x86 各级页表间按位与——stage2 的 PML4[0]/PDPT[0]
  都是 0x3（supervisor），只在 PDE 开 U/S 没用，三级一起补才放行。
- 地址规划避开 KASLR：用户程序 0x02000000、用户栈 0x02400000、RSP0
  0x3F00000 全在 KASLR 下限（0x4000000）之下，不会被内核随机拷贝踩中。

## V0.5 亮点

- 真中断：IDT 全 256 向量 + 8259 PIC 重映射（master 0x20 / slave 0x28），
  中断桩统一走帧指针（RDI），被中断现场完整保存恢复。
- PIT 时钟：通道 0 ~100Hz，`xhg_ticks` 内核时钟在走。
- PS/2 键盘：IRQ1 驱动，set-1 扫描码转 ASCII，256 字节环形缓冲，
  `keyboard_getchar` 阻塞式 `sti;hlt;cli` 等键。
- 交互 shell：提示符 `xhg> `，回显 + 退格，命令
  `help / version / echo / ticks / uptime / clear`。
- 控制台补 `console_clear()` 与 `console_puthex()`。

## V0.4 亮点

- 自点亮控制台：COM1 串口 + Bochs dispi 1024x768x32 线性帧缓冲（内核自己
  点屏，不依赖 stage2 的 VBE 扫描），8x8 ROM 字体 2 倍放大。
- 帧缓冲映射：从 PCI 00:02.0 BAR0 读物理地址，挂到 stage2 现有
  PDPT@0x2000[3] 下新开的 PD@0x7000，按 3MiB 表面跨度补满 2MiB 大页
  （V0.3 的崩溃根因：只映射了 1 个 2MiB 页，清屏清到 y=512 就越界）。
- 开机销账：ATA PIO 写 LBA 450 账本，内核健康走到横幅后清零 fail_count，
  stage2 据此决定下次开机是否进救援倒计时。

## 构建

```sh
sh build.sh          # 产出 build/kernel.elf 与 build/kernel.bin
```

需要 gcc（-m64 freestanding）、ld、nasm、qemu-system-x86_64。

## 组镜像与点火

见 `rebuild_image.sh`：用 kernel.bin 的字节数/字节和/`__bss_end` 重算
stage2 参数，组装 64MB 镜像（LBA0 引导、LBA1-8 stage2、LBA9 内核、
LBA100000 救援壳），然后：

```sh
qemu-system-x86_64 -cpu core2duo -m 128M -drive format=raw,file=floppy.img,if=ide \
  -display none -serial file:/tmp/serial.log
```

注意：镜像按**硬盘**（`if=ide`）挂载点火。当前环境的 SeaBIOS 对软盘的
AH=42h 扩展读有缺陷（实测 8 扇区都读不出，CHS 读正常），挂硬盘后
扩展读写全部正常，引导代码零改动（盘号信箱 [0x5818] 自动跟随）。

## 目录

- `kernel/` — 内核 C/汇编源码（entry.S 沿用豆包 V0.3 骨架，其余为重写）
- `boot/` — XHG OS 血统的引导链（boot.asm + stage2.asm，nasm 参数化）
- `build.sh` / `rebuild_image.sh` — 构建与组镜像脚本
