#!/bin/sh
# mkimg.sh boot.bin kernel.bin obraz
# Vytvori 32MB FAT16 svazek; kernel lezi za nim (sektory 65536+), takze svazku
# neubira misto a pri novem buildu se ho nikdo nedotkne.
# Kdyz obraz uz existuje, prepise jen zavadec a kernel.
set -e
BOOT=$1 KERNEL=$2 IMG=$3
KLBA=65536          # stejna hodnota je v boot/boot.asm
KMAX=896            # 448 KB: do pameti pod 0x80000
PMAX=1024           # 512 KB dat pro editor, hned za jadrem (kernel/pack.c)
PAK=$(dirname "$KERNEL")/data.pak
size=$(stat -c %s "$KERNEL")
if [ "$size" -gt $(( KMAX * 512 )) ]; then
    echo "Kernel je moc velky: $size bajtu" >&2
    exit 1
fi
if [ ! -f "$IMG" ]; then
    tmp=$(mktemp -d)
    trap 'rm -rf "$tmp"' EXIT
    mkfs.fat -C -F 16 -R 256 -s 4 -n KALASHOS "$tmp/new.img" 32768 >/dev/null
    sh "$(dirname "$0")/addfiles.sh" "$tmp/new.img"
    cp "$tmp/new.img" "$IMG"
fi
put() { dd if="$1" of="$IMG" bs=1 skip="$2" seek="$3" count="$4" conv=notrunc status=none; }
put "$BOOT" 0 0 3               # skok
put "$BOOT" 62 62 450           # kod za BPB (samotny BPB je od mkfs.fat)
if [ "$(stat -c %s "$PAK")" -gt $(( PMAX * 512 )) ]; then echo "data.pak je moc velky" >&2; exit 1; fi
truncate -s $(( (KLBA + KMAX + PMAX) * 512 )) "$IMG"
dd if="$KERNEL" of="$IMG" bs=512 seek=$KLBA conv=notrunc status=none
dd if="$PAK" of="$IMG" bs=512 seek=$(( KLBA + KMAX )) conv=notrunc status=none
echo "$IMG hotovo (kernel $size bajtu)"
