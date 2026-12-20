#!/bin/bash
# Test of the sub-system model on the "msoc-subsys-test" machine (the always-on sub-systems
# of msoc without the AP): builds the probe firmware (tests/subsys/probe.S) for the mailbox
# of each sub-system and runs tests/subsys/subsys_test.py, which plays the AP through QEMU's
# qtest socket. No device is needed and none is touched; it takes a few seconds.
#
# Usage: scripts/subsys_test.sh [esca]
#   esca     test the ESCA firmware instead (subsys/esca, built by scripts/esca_fw_build.sh):
#            tests/subsys/esca_ipc_test.py does on the test machine what the kernel's ESCA
#            driver does, from reading the firmware's tables to requests on every kind of
#            channel.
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
if [ "${1:-}" = "esca" ]; then
  shift
  ESCA_OUT=$OUT/esca CLANG_BIN=$B $ROOT/scripts/esca_fw_build.sh > /dev/null
  exec python3 $T/esca_ipc_test.py --qemu $QEMU --phy0 $OUT/esca/esca_phy0.bin \
    --app $OUT/esca/esca_app.bin "$@"
fi
# the mailbox of a sub-system in its own memory map: AP address + 0x90000000
for v in apm0:0xa4d50000 asm:0xa4cb0000; do
  n=${v%%:*}
  $B/clang --target=arm-none-eabi -mcpu=cortex-m55 -DMBOX=${v##*:} -c -o $OUT/probe_$n.o $T/probe.S
  $B/ld.lld -T $T/probe.ld -o $OUT/probe_$n.elf $OUT/probe_$n.o
  $B/llvm-objcopy -O binary $OUT/probe_$n.elf $OUT/probe_$n.bin
done
exec python3 $T/subsys_test.py --qemu $QEMU --apm0 $OUT/probe_apm0.bin --asm $OUT/probe_asm.bin "$@"
