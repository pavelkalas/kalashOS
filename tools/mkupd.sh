#!/bin/sh
# mkupd.sh boot.bin kernel.bin data.pak vystup - podepsany balicek pro prikaz UPDATE.
# Soukromy klic je v keys/update.pem a do gitu nepatri. Kdo ho ztrati, uz nevyda aktualizaci,
# kterou by nainstalovane systemy prijaly; kdo ho ziska, muze jim podstrcit cokoliv.
# Novy klic: smazat kernel/updkey.inc a spustit znovu (stare instalace pak UPDATE neprijmou).
set -e
KEY=${KALASH_KEY:-keys/update.pem} INC=${KALASH_INC:-kernel/updkey.inc}
if [ "$1" = klic ]; then                                 # mkupd.sh klic: jen vyrobit klic
    [ ! -f "$INC" ] || { echo "$INC uz existuje" >&2; exit 1; }
    mkdir -p "$(dirname "$KEY")"
    [ -f "$KEY" ] || { openssl ecparam -name prime256v1 -genkey -noout -out "$KEY"; chmod 600 "$KEY"; }
    { echo "/* verejny klic pro UPDATE, vyrobil tools/mkupd.sh */"
      echo "static const u8 update_key[65] = {"
      openssl ec -in "$KEY" -pubout -outform DER -conv_form uncompressed 2>/dev/null | tail -c 65 | od -An -v -tx1 | sed 's/ \([0-9a-f][0-9a-f]\)/0x\1,/g; s/^/    /'
      echo "};"; } > "$INC"
    echo "Klic je v $KEY, zalohujte si ho mimo tenhle pocitac."
    exit
fi
BOOT=$1 KERNEL=$2 PAK=$3 OUT=$4
[ -f "$KEY" ] || { echo "Chybi soukromy klic $KEY, bez nej balicek podepsat nejde." >&2; exit 1; }
VER=${KALASH_VER:-$(sed -n 's/^#define OS_VER *"\(.*\)"/\1/p' kernel/kernel.h)}
le() { printf "\\$(printf %o $(($1 & 255)))\\$(printf %o $(($1 >> 8 & 255)))\\$(printf %o $(($1 >> 16 & 255)))\\$(printf %o $(($1 >> 24)))"; }
pad() { cat; head -c "$1" /dev/zero; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
{ printf KALASHUP
  printf %s "$VER" | pad 16 | head -c 16
  le "$(stat -c %s "$KERNEL")"; le "$(stat -c %s "$PAK")"
  head -c 512 "$BOOT"; cat "$KERNEL" "$PAK"; } > "$tmp/telo"
openssl dgst -sha256 -sign "$KEY" -out "$tmp/podpis" "$tmp/telo"
n=$(stat -c %s "$tmp/podpis")
mkdir -p "$(dirname "$OUT")"
{ cat "$tmp/telo"; printf "\\$(printf %o "$n")"; pad 80 < "$tmp/podpis" | head -c 79; } > "$OUT"
echo "$OUT hotovo (verze $VER, $(stat -c %s "$OUT") bajtu)"
