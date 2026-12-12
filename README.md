# XHG Turbo X

64 位自研内核（原生 XHG64 ABI，不带 Linux 兼容层）。当前版本 **V0.5 (lingguang rewrite)**。

> 分支约定：豆包（外部 AI）产出的设计稿与内核骨架只进 `hjmnbyd/xhg-os` 仓库的
> `doubao` 分支，不发正式版；本仓库 `main` 只放灵光重写的正式版本。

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
