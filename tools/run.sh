#!/bin/sh
# run.sh [obraz [dalsi volby QEMU...]] - spusti KalashOS v QEMU (okno pres WSLg)
# Sit nastavi podle \SYSTEM\SETTINGS.CFG na disku; kdyz ji KalashOS zmeni, pri restartu
# skonci QEMU se stavem 99 a tady se spusti znovu.
IMG=${1:-kalashos.img}
[ $# -gt 0 ] && shift
export MTOOLSRC=/dev/null
# Dve okna nad jednim diskem by si navzajem prepisovala soubory
exec 9>"/tmp/kalashos-$(realpath "$IMG" | cksum | cut -d' ' -f1).lock"
flock -n 9 || { echo "KalashOS s timto diskem uz bezi v jinem okne. Nejdriv ho zavrete." >&2; exit 1; }
# Ping z virtualniho pocitace potrebuje v Linuxu povolene ICMP sockety (jen do restartu WSL)
[ "$(id -u)" = 0 ] && sysctl -qw net.ipv4.ping_group_range="0 2147483647" 2>/dev/null
ACCEL=
[ -w /dev/kvm ] && ACCEL="-accel kvm"

# Zvuk reproduktoru: Linux i WSLg maji PulseAudio; kdyz nejede, hraje se potichu
SOUND=
for a in pa,id=snd0 pa,id=snd0,server=unix:/mnt/wslg/PulseServer; do
    echo quit | timeout 5 qemu-system-i386 -M none -display none -monitor stdio -audiodev "$a" >/dev/null 2>&1 && { SOUND="-audiodev $a -machine pcspk-audiodev=snd0"; break; }
done

# hodnota z nastaveni, jen cislice a tecky (jde do prikazove radky)
get() { printf '%s\n' "$CFG" | sed -n "s/^$1=\([0-9.][0-9.]*\)\$/\1/p" | head -n 1; }
# vezme QEMU takovou sit? (volny port, platne adresy)
try() { echo quit | qemu-system-i386 -M none -display none -monitor stdio -netdev "$1" >/dev/null 2>&1; }

while :; do
    CFG=$(mtype -i "$IMG" ::/SYSTEM/SETTINGS.CFG 2>/dev/null | tr -d '\r')
    GPORT=$(get web_port); GPORT=${GPORT:-80}
    GIP=10.0.2.15 NET=user,id=n0
    if [ "$(get sit_rucne)" = 1 ]; then
        ip=$(get ip) mask=$(get maska) gw=$(get brana) dns=$(get dns)
        manual="user,id=n0,net=$ip/$mask,host=$gw,dhcpstart=$ip"
        if try "$manual,dns=$dns"; then GIP=$ip NET="$manual,dns=$dns"
        elif try "$manual"; then GIP=$ip NET=$manual          # DNS mimo mistni sit, treba 1.1.1.1
        else echo "Sit $ip/$mask s branou $gw QEMU neumi, zustava 10.0.2.0/24. Opravte ji v SETTINGS." >&2
        fi
    fi
    HOST=
    for p in $(seq 8080 8099); do
        fwd="hostfwd=tcp:127.0.0.1:$p-$GIP:$GPORT"
        if try "$NET,$fwd"; then NET="$NET,$fwd" HOST="$p:$GPORT:$GIP"; break; fi
    done
    [ -n "$HOST" ] && echo "HTTP server z KalashOS bude na http://localhost:$p/ (prikaz SERVE)"
    qemu-system-i386 -name KalashOS -m 64 -cpu max $SOUND $ACCEL -accel tcg \
        -netdev "$NET" -device e1000,netdev=n0 \
        -fw_cfg name=opt/kalash/host,string="${HOST:-0}" -device isa-debug-exit,iobase=0xf4,iosize=0x04 \
        -drive file="$IMG",format=raw,if=ide,file.locking=off -rtc base=localtime \
        -vga std -display gtk,zoom-to-fit=off "$@"
    r=$?
    [ $r = 99 ] || exit $r
done
