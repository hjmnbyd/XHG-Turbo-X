#!/bin/sh
# Rebuild Turbo X floppy.img from build/kernel.bin (lingguang rewrite).
# Usage: sh rebuild_image.sh   (run build.sh first)
set -eu
cd "$(dirname "$0")"
IMGDIR=${IMGDIR:-../imgbuild}

KFILE=$(wc -c < build/kernel.bin)
KSUM=$(python3 -c "print(sum(open('build/kernel.bin','rb').read()) & 0xFFFFFFFF)")
BEND=$(nm build/kernel.elf | awk '$3=="__bss_end" {print "0x"$1}')
KSLOTS=$(( (0x8000000 - 0x4000000 - 0x508000 - 0x1000) / 4096 ))
echo "KFILE=$KFILE KSUM=$KSUM BEND=$BEND KSLOTS=$KSLOTS"

mkdir -p "$IMGDIR"
cp build/kernel.bin "$IMGDIR/kernel.bin"
nasm -f bin -o "$IMGDIR/boot.bin" -DBEND=$BEND -DKBASE=0x9000 -DKLINK=0x4000000 boot/boot.asm
nasm -f bin -o "$IMGDIR/stage2.bin" -DKFILE_BYTES=$KFILE -DKSUM=$KSUM -DZBYTES=0x508000 \
    -DKSLOTS=$KSLOTS -DBEND=$BEND -DKBASE=0x9000 -DKLINK=0x4000000 -DRSECT=7 boot/stage2.asm

rm -f "$IMGDIR/floppy.img"
truncate -s 64M "$IMGDIR/floppy.img"
dd if="$IMGDIR/boot.bin"   of="$IMGDIR/floppy.img" bs=512 seek=0      conv=notrunc status=none
dd if="$IMGDIR/stage2.bin" of="$IMGDIR/floppy.img" bs=512 seek=1      conv=notrunc status=none
dd if="$IMGDIR/kernel.bin" of="$IMGDIR/floppy.img" bs=512 seek=9      conv=notrunc status=none
[ -f "$IMGDIR/rescue.bin" ] && dd if="$IMGDIR/rescue.bin" of="$IMGDIR/floppy.img" bs=512 seek=100000 conv=notrunc status=none
echo "floppy.img rebuilt at $IMGDIR/floppy.img"
