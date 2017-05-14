#!/bin/sh
# Spusti KalashOS v QEMU (okno pres WSLg)
IMG=${1:-kalashos.img}
# Ping z virtualniho pocitace potrebuje v Linuxu povolene ICMP sockety (jen do restartu WSL)
[ "$(id -u)" = 0 ] && sysctl -qw net.ipv4.ping_group_range="0 2147483647" 2>/dev/null
ACCEL=
[ -w /dev/kvm ] && ACCEL="-accel kvm"
exec qemu-system-i386 -name KalashOS -m 64 -cpu max $ACCEL -accel tcg \
    -netdev user,id=n0 -device e1000,netdev=n0 \
    -drive file="$IMG",format=raw,if=ide,file.locking=off -rtc base=localtime \
    -vga std -display gtk,zoom-to-fit=off
