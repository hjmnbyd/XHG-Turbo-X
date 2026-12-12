#!/bin/sh
# XHG Turbo X V0.6 freestanding 64-bit kernel build (lingguang rewrite).
set -eu
cd "$(dirname "$0")"

CC=${CC:-gcc}
CFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-builtin -nostdlib -Os -Wall -mno-mmx -mno-sse -mno-sse2 -mno-sse3 -mno-red-zone -ffunction-sections -fdata-sections"
UCFLAGS="-m64 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -nostdlib -Os -Wall -mno-mmx -mno-sse -mno-red-zone"

mkdir -p build build/user
rm -f build/*.o build/*.elf build/*.bin build/user/*.o build/user/*.elf build/user/*.bin

echo "[0/4] Building ring-3 user programs..."
"$CC" $UCFLAGS -c user/hello.c -o build/user/hello.o
ld -T user/link.ld -o build/user/hello.elf build/user/hello.o
objcopy -O binary build/user/hello.elf build/user_prog.bin
"$CC" $UCFLAGS -c user/forkdemo.c -o build/user/forkdemo.o
ld -T user/link.ld -o build/user/forkdemo.elf build/user/forkdemo.o
objcopy -O binary build/user/forkdemo.elf build/user_forkdemo.bin
"$CC" $UCFLAGS -c user/crash.c -o build/user/crash.o
ld -T user/link.ld -o build/user/crash.elf build/user/crash.o
objcopy -O binary build/user/crash.elf build/user_crash.bin
"$CC" $UCFLAGS -c user/grow.c -o build/user/grow.o
ld -T user/link.ld -o build/user/grow.elf build/user/grow.o
objcopy -O binary build/user/grow.elf build/user_grow.bin
"$CC" $UCFLAGS -c user/waitdemo.c -o build/user/waitdemo.o
ld -T user/link.ld -o build/user/waitdemo.elf build/user/waitdemo.o
objcopy -O binary build/user/waitdemo.elf build/user_waitdemo.bin
"$CC" $UCFLAGS -c user/killdemo.c -o build/user/killdemo.o
ld -T user/link.ld -o build/user/killdemo.elf build/user/killdemo.o
objcopy -O binary build/user/killdemo.elf build/user_killdemo.bin
"$CC" $UCFLAGS -c user/brkdemo.c -o build/user/brkdemo.o
ld -T user/link.ld -o build/user/brkdemo.elf build/user/brkdemo.o
objcopy -O binary build/user/brkdemo.elf build/user_brkdemo.bin
"$CC" $UCFLAGS -c user/bgdemo.c -o build/user/bgdemo.o
ld -T user/link.ld -o build/user/bgdemo.elf build/user/bgdemo.o
objcopy -O binary build/user/bgdemo.elf build/user_bgdemo.bin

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

echo "kernel.bin: $KBYTES bytes"
echo "__bss_end: $BEND"
echo "Build complete: turbo-x/build/kernel.elf and turbo-x/build/kernel.bin"
