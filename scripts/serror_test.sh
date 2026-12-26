#!/bin/bash
# Test how the msoc machine reports a bus error to the AP (tests/serror): as an SError for
# stores and for loads from memory that is not Write-Back Normal memory, with the masking
# and routing of the architecture; and with the machine option async-abort=off as
# synchronous aborts, QEMU's usual behaviour. The SFR ranges give the same bus error where no
# block is, and read as zero there with empty-sfr=zero. The test runs as the boot ROM, without
# firmware or Android. A second part starts the GKI kernel and lets a module make the access:
# Linux panics with "SError Interrupt" or, for a synchronous abort, with an internal error.
#
# Usage: scripts/serror_test.sh
#   QEMU=<binary>    default build/qemu/qemu-system-aarch64
#   OUT=<dir>        default build/serror-test
#   KEEP_LOG=1       keep QEMU's log of exceptions ($OUT/<name>.qemu.log)
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
QEMU=${QEMU:-$ROOT/build/qemu/qemu-system-aarch64}
OUT=${OUT:-$ROOT/build/serror-test}
T=$ROOT/tests/serror
mkdir -p $OUT
rc=0
run() {   # name, compiler option, machine option
  aarch64-linux-gnu-gcc -O1 -Wall -ffreestanding -nostdlib -mgeneral-regs-only -fno-pic \
    -fno-stack-protector -fno-builtin -static -no-pie $2 -T $T/serror.ld -Wl,--build-id=none \
    -Wl,--no-warn-rwx-segments \
    -o $OUT/$1.elf $T/start.S $T/serror.c
  aarch64-linux-gnu-objcopy -O binary $OUT/$1.elf $OUT/$1.bin
  echo "== msoc$3"
  timeout -k 5 60 $QEMU -machine msoc,subsys=off$3 -cpu max -m 1G -smp 1 -accel tcg \
    -nodefaults -display none -no-reboot -serial file:$OUT/$1.txt -bios $OUT/$1.bin \
    -semihosting-config enable=on,target=native \
    ${KEEP_LOG:+-d int,guest_errors -D $OUT/$1.qemu.log} || echo "QEMU ended with $?"
  cat $OUT/$1.txt
  grep -q '^RESULT PASS' $OUT/$1.txt || rc=1
}
run async "" ""
run sync -DSYNC ",async-abort=off"
run zero -DZERO ",empty-sfr=zero"

# Linux: the prebuilt GKI kernel, started directly, with tests/serror/init.c and the module
# modules/msoc_buserr_test (scripts/ko_build.sh msoc_buserr_test) as the whole user space.
KO=$ROOT/build/modules/msoc_buserr_test/msoc_buserr_test.ko
if [ ! -f $KO ] || [ ! -f $ROOT/cf/arm64/boot.img ]; then
  echo "== Linux: skipped (no $KO or no cf/arm64/boot.img)"; exit $rc
fi
mkdir -p $OUT/root
aarch64-linux-gnu-gcc -static -O2 -Wall -o $OUT/root/init $T/init.c
cp $KO $OUT/root/
(cd $OUT/root && find . | cpio -o -H newc --quiet) > $OUT/initrd.cpio
python3 - $ROOT/cf/arm64/boot.img $OUT/Image <<'P'
import struct, sys
d = open(sys.argv[1], "rb").read()
open(sys.argv[2], "wb").write(d[4096:4096 + struct.unpack("<I", d[8:12])[0]])
P
linux() {   # operation, machine option, text the kernel has to print
  local log=$OUT/linux_$1${2:+_off}.txt
  timeout -k 5 ${TIMEOUT:-240} $QEMU -machine msoc,secure=off,subsys=off$2 -cpu max -m 1G -smp 2 \
    -accel tcg,thread=multi -nodefaults -display none -no-reboot -serial file:$log \
    -kernel $OUT/Image -initrd $OUT/initrd.cpio \
    -append "console=ttyAMA0 loglevel=7 panic=1 buserr=$1" > /dev/null 2>&1 || true
  if grep -a -q "$3" $log && ! grep -a -q "NO PANIC" $log; then
    echo "PASS  Linux, $1${2:+, async-abort=off}: $(grep -a -m1 -o "$3.*" $log | tr -d '\r' | cut -c1-90)"
  else
    echo "FAIL  Linux, $1${2:+, async-abort=off}: no \"$3\" ($log)"; tail -5 $log; rc=1
  fi
}
echo "== Linux on msoc,secure=off"
linux store   ""                 "SError Interrupt on CPU"
linux load    ""                 "SError Interrupt on CPU"
linux load_wb ""                 "synchronous external abort"
linux store   ",async-abort=off" "synchronous external abort"
exit $rc
