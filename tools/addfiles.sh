#!/bin/sh
# addfiles.sh obraz - doplni na disk soubory z disk/; co uz tam je, neprepise
# (KalashOS pritom nesmi bezet)
set -e
export MTOOLSRC=/dev/null
IMG=$1
SRC=$(dirname "$0")/../disk
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
has() { mdir -b -i "$IMG" "::$1" >/dev/null 2>&1; }
(cd "$SRC" && find . -mindepth 1 | sort) | while read -r f; do
    f=${f#./}
    has "/$f" && continue
    if [ -d "$SRC/$f" ]; then mmd -i "$IMG" "::/$f"; continue; fi
    iconv -f UTF-8 -t CP852 "$SRC/$f" | sed 's/\r*$/\r/' > "$tmp"      # UTF-8/LF -> CP852/CRLF
    mcopy -i "$IMG" "$tmp" "::/$f" </dev/null
    echo "pridano: $f"
done
