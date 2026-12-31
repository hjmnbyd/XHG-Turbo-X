#!/bin/sh
# XHG Turbo X V0.11 freestanding 64-bit kernel build (lingguang rewrite).
# User programs are linked as ELF64 and embedded whole; the kernel's
# ELF loader (kernel/elf.c) parses them at run time.
set -eu
cd "$(dirname "$0")"

CC=${CC:-gcc}
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -Os -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone -ffunction-sections -fdata-sections"
UCFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -nostdlib -Os -Wall -mno-mmx -mno-sse -mno-red-zone"

mkdir -p build build/user
rm -f build/*.o build/*.elf build/*.bin build/user/*.o build/user/*.elf build/user/*.bin

echo "[0/4] Building ring-3 user programs (ELF64)..."
for src in hello forkdemo crash grow waitdemo killdemo brkdemo bgdemo sigdemo sigq schedstat fsdir disk dfs pipeb pipewb fsdemo pingpong alarmdemo priodemo argsdemo hotpdemo gfxdemo notes bigpipe bigfile dirs rename append write trunc ed wc report eofpipe bench nic; do
    "$CC" $UCFLAGS -c "user/$src.c" -o "build/user/$src.o"
    ld -T user/link.ld -o "build/user/$src.elf" "build/user/$src.o"
done

echo "[1/4] Assembling 64-bit entry..."
for f in kernel/*.S; do
    base=$(basename "$f" .S)
    "$CC" $CFLAGS -c "$f" -o "build/$base.o"
done

echo "[2/4] Compiling kernel C sources..."
for f in kernel/*.c; do
    base=$(basename "$f" .c)
    "$CC" $CFLAGS -c "$f" -o "build/$base.o"
done

echo "[3/4] Linking kernel..."
ld -T kernel/link.ld --gc-sections --undefined=xhg_syscall -o build/kernel.elf build/*.o
objcopy -O binary build/kernel.elf build/kernel.bin

echo "[4/4] Checking image and BSS..."
KBYTES=$(wc -c < build/kernel.bin)
BEND=$(nm build/kernel.elf | awk '$3=="__bss_end" {print $1}')
if [ -z "$BEND" ]; then
    BEND=0
else
    BEND=$(python3 -c "import sys; print(int(sys.argv[1], 16))" "${BEND#0x}")
fi

if [ "$BEND" -gt $((0x4500000)) ]; then
    echo "error: __bss_end=$BEND exceeds 0x4500000"
    exit 1
fi

# V0.45 boot-chain gate: the kernel file lives at disk LBA 9..1277 (the
# XDFS superblock moved to LBA 1278 in V0.45) and loads at RAM
# 0x9000..0x9BFFF (the fine page tables live at 0x9C000). The RAM side
# binds: 1176 sectors = 602112 bytes (disk side allows 1269 sectors).
if [ "$KBYTES" -gt 602112 ]; then
    echo "error: kernel.bin=$KBYTES exceeds the boot-chain limit 602112 bytes (RAM LBA 9..1184 -> 0x9000..0x9BFFF; disk side LBA 9..1277)"
    exit 1
fi

echo "kernel.bin: $KBYTES bytes"
echo "__bss_end: $BEND"
echo "Build complete: turbo-x/build/kernel.elf and turbo-x/build/kernel.bin"
