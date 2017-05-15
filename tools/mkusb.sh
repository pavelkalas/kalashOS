#!/bin/sh
# mkusb.sh boot.bin mbr.bin kernel.bin obraz - instalacni obraz na flashku (nebo disk pro jiny virtualni pocitac)
# Rozlozeni je stejne jako po instalaci (kernel/install.c): MBR, oddil od sektoru 2048, v nem FAT16
# s 2048 vyhrazenymi sektory, kde je od 8. jadro a za nim slovniky.
set -e
BOOT=$1 MBR=$2 KERNEL=$3 IMG=$4
PART=2048 RSV=2048 KREL=8 KMAX=896 SECS=${SECS:-131072}      # 64 MB; pro CD mene (Makefile)
PAK=$(dirname "$KERNEL")/data.pak
HERE=$(dirname "$0")
[ "$(stat -c %s "$KERNEL")" -le $(( KMAX * 512 )) ] || { echo "Kernel je moc velky" >&2; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
V=$tmp/vol
mkfs.fat -C -F 16 -R $RSV -s 4 -h $PART -n KALASHOS "$V" $(( SECS / 2 )) >/dev/null
sh "$HERE/addfiles.sh" "$V" >/dev/null
MTOOLSRC=/dev/null; export MTOOLSRC
mmd -i "$V" ::/EFI ::/EFI/BOOT
mcopy -i "$V" "$(dirname "$KERNEL")/bootx64.efi" ::/EFI/BOOT/BOOTX64.EFI
put() { dd if="$1" of="$2" bs=1 skip="$3" seek="$4" count="$5" conv=notrunc status=none; }
bin() { printf "$1" > "$tmp/b"; put "$tmp/b" "$2" 0 "$3" "$4"; }
put "$BOOT" "$V" 0 0 3
put "$BOOT" "$V" 62 62 450
bin 'KALASHOS' "$V" 3 8
bin '\010\000\000\000' "$V" 494 4       # KREL
bin '\001' "$V" 500 1                   # instalacni medium
dd if="$KERNEL" of="$V" bs=512 seek=$KREL conv=notrunc status=none
dd if="$PAK" of="$V" bs=512 seek=$(( KREL + KMAX )) conv=notrunc status=none
rm -f "$IMG"
truncate -s $(( (PART + SECS + 34) * 512 )) "$IMG"
dd if="$MBR" of="$IMG" conv=notrunc status=none
# aktivni oddil typu EFI (FAT16) od sektoru 2048 (0x800), delka SECS
bin '\200\376\377\377\357\376\377\377\000\010\000\000' "$IMG" 446 12
bin "$(printf '\\%03o\\%03o\\%03o\\%03o' $(( SECS & 255 )) $(( SECS >> 8 & 255 )) $(( SECS >> 16 & 255 )) $(( SECS >> 24 )))" "$IMG" 458 4
head -c 4 /dev/urandom > "$tmp/b"; put "$tmp/b" "$IMG" 0 440 4
dd if="$V" of="$IMG" bs=512 seek=$PART conv=notrunc status=none
echo "$IMG hotovo"
