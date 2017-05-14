#!/bin/sh
# mkimg.sh boot.bin kernel.bin obraz
# Vytvori 32MB FAT16 disk; kernel lezi v rezervovanych sektorech 1-255.
# Kdyz obraz uz existuje, prepise jen zavadec a kernel.
set -e
BOOT=$1 KERNEL=$2 IMG=$3
RESERVED=256
size=$(stat -c %s "$KERNEL")
if [ "$size" -gt $(( (RESERVED - 1) * 512 )) ]; then
    echo "Kernel je moc velky: $size bajtu" >&2
    exit 1
fi
if [ ! -f "$IMG" ]; then
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    mkfs.fat -C -F 16 -R $RESERVED -s 4 -n KALASHOS "$tmp/new.img" 32768 >/dev/null
    sh "$(dirname "$0")/addfiles.sh" "$tmp/new.img"
    cp "$tmp/new.img" "$IMG"
fi
put() { dd if="$1" of="$IMG" bs=1 skip="$2" seek="$3" count="$4" conv=notrunc status=none; }
put "$BOOT" 0 0 3               # skok
put "$BOOT" 62 62 450           # kod za BPB (samotny BPB je od mkfs.fat)
dd if="$KERNEL" of="$IMG" bs=512 seek=1 conv=notrunc status=none
echo "$IMG hotovo (kernel $size bajtu)"
