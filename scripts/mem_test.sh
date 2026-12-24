#!/bin/bash
# Test that a page keeps its content while the kernel changes its mapping (swap, mremap,
# protection), without Android: the prebuilt GKI kernel, tests/mem/init.c and
# tests/mem/memstress.c as the whole user space, swap on zram as in
# Android. The first run copies zram.ko and zsmalloc.ko from the running device (system_dlkm).
#
# Usage: scripts/mem_test.sh [memstress options]     default: -s 20 -p 2 -t 3 -m 8
#   QEMU=<binary>    default build/qemu/qemu-system-aarch64
#   MACHINE=<-M ..>  default msoc,secure=off,subsys=off
#   CPU=<-cpu ..>    default max
#   SMP=<n>          default 8
#   OUT=<dir>        default build/mem-test
#   KEEP_LOG=1       show the whole kernel log
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
QEMU=${QEMU:-$ROOT/build/qemu/qemu-system-aarch64}
OUT=${OUT:-$ROOT/build/mem-test}
[ $# -gt 0 ] || set -- -s 20 -p 2 -t 3 -m 8
mkdir -p $OUT/root
A="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
for m in zsmalloc zram; do
  [ -s $OUT/root/$m.ko ] || $A shell "su 0 cat /system_dlkm/lib/modules/$m.ko" < /dev/null > $OUT/root/$m.ko ||
    { rm -f $OUT/root/$m.ko; echo "no $m.ko and no running device to take it from" >&2; exit 1; }
done
aarch64-linux-gnu-gcc -static -O2 -Wall -o $OUT/root/init $ROOT/tests/mem/init.c
aarch64-linux-gnu-gcc -static -O2 -Wall -pthread -o $OUT/root/memstress $ROOT/tests/mem/memstress.c
(cd $OUT/root && find . | cpio -o -H newc --quiet) > $OUT/initrd.cpio
python3 - $ROOT/cf/arm64/boot.img $OUT/Image <<'P'
import struct, sys
d = open(sys.argv[1], "rb").read()
open(sys.argv[2], "wb").write(d[4096:4096 + struct.unpack("<I", d[8:12])[0]])
P
args=$(IFS=,; echo "$*")
timeout -k 5 ${TIMEOUT:-300} $QEMU -M ${MACHINE:-msoc,secure=off,subsys=off} -cpu ${CPU:-max} -smp ${SMP:-8} -m 1G \
  -accel tcg,thread=multi -display none -nodefaults -no-reboot -serial file:$OUT/console.log \
  -kernel $OUT/Image -initrd $OUT/initrd.cpio \
  -append "console=ttyAMA0 loglevel=4 ${APPEND:-} memstress=$args" ${QEMU_ARGS:-} \
  || echo "QEMU ended with $?"
if [ -n "${KEEP_LOG:-}" ]; then cat $OUT/console.log; else
  grep -a -vE '^(BAD|\[)' $OUT/console.log | tail -12; grep -a -m3 '^BAD' $OUT/console.log || true
fi
grep -a -q "^RESULT PASS" $OUT/console.log
