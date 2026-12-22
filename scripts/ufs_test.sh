#!/bin/bash
# Test the UFS block of the machine (machine/hw/arm/msoc_ufs.c) and the UFS host driver
# (modules/ufs_exynos) without Android: the prebuilt GKI kernel, started directly by QEMU with
# the driver and a small init (tests/ufs/init.c).
#
# Usage: scripts/ufs_test.sh [test,test...]    default: rw,parallel,idle
#   QEMU=<binary>       default build/qemu/qemu-system-aarch64
#   OUT=<dir>           where the initramfs, the disk image and the log go (default
#                       build/ufs-test)
#   DEVICE_OPTS=<list>  properties of the UFS controller, e.g.
#                       "x-fault-inject-tag=3,x-fault-inject-mode=abort-success"
#   KEEP_LOG=1          show the whole kernel log
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
QEMU=${QEMU:-$ROOT/build/qemu/qemu-system-aarch64}
OUT=${OUT:-$ROOT/build/ufs-test}
TESTS=${1:-rw,parallel,idle}
KO=$ROOT/build/modules/ufs_exynos/ufs-exynos-core.ko
[ -f $KO ] || { echo "run scripts/ko_build.sh ufs_exynos first" >&2; exit 1; }
mkdir -p $OUT/root/{proc,sys,dev}
aarch64-linux-gnu-gcc -static -O2 -Wall -o $OUT/root/init $ROOT/tests/ufs/init.c
cp $KO $OUT/root/
(cd $OUT/root && find . | cpio -o -H newc --quiet) > $OUT/initrd.cpio
python3 - $ROOT/cf/arm64/boot.img $OUT/Image <<'P'
import struct, sys
d = open(sys.argv[1], "rb").read()
open(sys.argv[2], "wb").write(d[4096:4096 + struct.unpack("<I", d[8:12])[0]])
P
truncate -s 256M $OUT/lu0.img
truncate -s 64M $OUT/lu1.img
gopt=()
IFS=, read -ra opts <<< "${DEVICE_OPTS:-}"
for o in "${opts[@]}"; do [ -n "$o" ] && gopt+=(-global "msoc-ufs.$o"); done
timeout -k 5 ${TIMEOUT:-180} $QEMU -M msoc,secure=off,ufs=on,subsys=off -cpu max,pauth=off -smp 4 -m 1G \
  -accel tcg,thread=multi -display none -nodefaults -no-reboot -serial file:$OUT/console.log \
  -kernel $OUT/Image -initrd $OUT/initrd.cpio \
  -append "console=ttyAMA0 loglevel=7 ufs_test=$TESTS" \
  -drive if=none,id=lu0,file=$OUT/lu0.img,format=raw -device ufs-lu,bus=ufs-bus.0,drive=lu0,lun=0 \
  -drive if=none,id=lu1,file=$OUT/lu1.img,format=raw -device ufs-lu,bus=ufs-bus.0,drive=lu1,lun=1 \
  ${gopt[@]+"${gopt[@]}"} ${QEMU_ARGS:-} 2>&1 || echo "QEMU ended with $?"
if [ -n "${KEEP_LOG:-}" ]; then cat $OUT/console.log; else
  grep -a -E "^(PASS|FAIL|unit|RESULT)" $OUT/console.log || tail -40 $OUT/console.log
fi
grep -a -q "^RESULT PASS" $OUT/console.log
