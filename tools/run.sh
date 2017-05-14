#!/bin/sh
# Spusti KalashOS v QEMU (okno pres WSLg)
IMG=${1:-kalashos.img}
ACCEL=
[ -w /dev/kvm ] && ACCEL="-accel kvm"
exec qemu-system-i386 -name KalashOS -m 64 $ACCEL -accel tcg \
    -drive file="$IMG",format=raw,if=ide,file.locking=off -rtc base=localtime \
    -vga std -display gtk,zoom-to-fit=off
