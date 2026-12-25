#!/bin/bash
# Test how the msoc machine reports a bus error to the AP (tests/serror): as an SError for
# stores and for loads from memory that is not Write-Back Normal memory, with the masking
# and routing of the architecture; and with the machine option async-abort=off as
# synchronous aborts, QEMU's usual behaviour. The test runs as the boot ROM, without
# firmware or Android.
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
exit $rc
