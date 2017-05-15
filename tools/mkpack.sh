#!/bin/sh
# mkpack.sh vystup soubory... - data pro editor (slovniky, dokumentace) v jednom balicku.
# Pro kazdy soubor: sektor s hlavickou "KPAK jmeno velikost", obsah v CP852, doplneno nulami na sektory.
# Balicek lezi na obrazu hned za jadrem (tools/mkimg.sh), cte ho kernel/pack.c.
set -e
OUT=$1; shift
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
: > "$OUT"
for f in "$@"; do
    case $f in
        *.efi) cp "$f" "$tmp"; f=$(basename "$f" | tr a-z A-Z) ;;       # zavadec pro UEFI beze zmeny
        *) tr -d '\r' < "$f" | iconv -f UTF-8 -t CP852 > "$tmp" ;;
    esac
    n=$(stat -c %s "$tmp")
    printf '%-512s' "KPAK $(basename "$f") $n " >> "$OUT"
    cat "$tmp" >> "$OUT"
    truncate -s $(( ($(stat -c %s "$OUT") / 512 + 1) * 512 )) "$OUT"
done
