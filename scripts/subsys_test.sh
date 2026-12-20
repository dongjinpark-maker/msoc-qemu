#!/bin/bash
# Test of the sub-system model on the "msoc-subsys-test" machine (the always-on sub-systems
# of msoc without the AP): builds the probe firmware (tests/subsys/probe.S) for the mailbox
# of each sub-system and runs tests/subsys/subsys_test.py, which plays the AP through QEMU's
# qtest socket. No device is needed and none is touched; it takes a few seconds.
#
# Usage: scripts/subsys_test.sh [--full]
#   --full   run the same test on the whole msoc machine instead: the boot chain and the
#            kernel start as in scripts/lk_run_standalone.sh (BOOT_CHAIN=msoc, copies of a
#            device's disks in build/dev) while the script uses the sub-systems through the
#            qtest socket. It also checks the mailbox interrupts in the AP's GIC.
#   QEMU_BIN=<file>   QEMU binary (default build/qemu/qemu-system-aarch64)
#   CLANG_BIN=<dir>   directory of clang, ld.lld and llvm-objcopy with a Cortex-M target
#                     (default: the prebuilt clang of the Trusty tree)
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
QEMU=${QEMU_BIN:-$ROOT/build/qemu/qemu-system-aarch64}
B=${CLANG_BIN:-$(ls -d $ROOT/src/trusty/prebuilts/clang/host/linux-x86/clang-r*/bin | tail -1)}
OUT=$ROOT/build/subsys-test
T=$ROOT/tests/subsys
mkdir -p $OUT
# the mailbox of a sub-system in its own memory map: AP address + 0x90000000
for v in apm0:0xa4d50000 asm:0xa4cb0000; do
  n=${v%%:*}
  $B/clang --target=arm-none-eabi -mcpu=cortex-m55 -DMBOX=${v##*:} -c -o $OUT/probe_$n.o $T/probe.S
  $B/ld.lld -T $T/probe.ld -o $OUT/probe_$n.elf $OUT/probe_$n.o
  $B/llvm-objcopy -O binary $OUT/probe_$n.elf $OUT/probe_$n.bin
done
if [ "${1:-}" = "--full" ]; then
  shift
  SOCK=$(mktemp -u /tmp/subsys_test.XXXXXX.sock)
  QEMU_BIN=$QEMU BOOT_CHAIN=msoc \
    QEMU_EXTRA="-qtest unix:$SOCK,server=on,wait=off -qtest-log /dev/null" \
    $ROOT/scripts/lk_run_standalone.sh 60 > $OUT/full_console.log 2>&1 &
  QPID=$!
  rc=0
  python3 $T/subsys_test.py --qemu $QEMU --apm0 $OUT/probe_apm0.bin --asm $OUT/probe_asm.bin \
    --connect $SOCK "$@" || rc=$?
  # the AP side goes on meanwhile: wait until its kernel has started
  for _ in $(seq 60); do
    grep -a -q 'Booting Linux' $OUT/full_console.log && break
    kill -0 $QPID 2> /dev/null || break
    sleep 1
  done
  kill $QPID 2> /dev/null; wait $QPID 2> /dev/null || true
  rm -f $SOCK
  grep -a -q 'Booting Linux' $OUT/full_console.log && echo "PASS  the AP booted to Linux meanwhile" \
    || { echo "FAIL  the AP did not reach Linux (see $OUT/full_console.log)"; rc=1; }
  exit $rc
fi
exec python3 $T/subsys_test.py --qemu $QEMU --apm0 $OUT/probe_apm0.bin --asm $OUT/probe_asm.bin "$@"
