#!/bin/bash
# Record the round trip of a KeyMint signing operation and collect what analyze.py needs.
#
#   scripts/rtrace/run.sh [runs]          (default 3)
#
# Before: the device runs with the plugin loaded, scripts/qemu-wrap/config.sh
#   QEMU_PLUGIN="$ROOT/build/rtrace/rtrace.so,out=$ROOT/build/rtrace/out/run,comm=<o>,entry_task=<o>"
# (offsets of this kernel: task_struct.comm from /sys/kernel/btf/vmlinux, __entry_task minus
# vectors from /proc/kallsyms; scripts/rtrace/kernel_offsets.py prints both), and with the attestation
# keys provisioned. Then:
#   build/rtrace/out/run.<n>.bin       the records (written by the plugin)
#   build/rtrace/dev/                  what analyze.py needs from the device (collect.sh)
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
T=/data/local/tmp/rtrace
runs=${1:-3}
sh0() { $ADB shell "su 0 sh -c '$*'" < /dev/null; }   # one command line, run by root's shell

grep -q '^QEMU_PLUGIN=.*rtrace.so.*entry_task=0x' $ROOT/scripts/qemu-wrap/config.sh || {
  echo "QEMU_PLUGIN not set (see above)" >&2; exit 1; }
rm -f $ROOT/build/rtrace/out/run.*.bin
sh0 mkdir -p $T
$ADB push -q $ROOT/build/rtrace/rtrace_app $T/
sh0 chmod 755 $T/rtrace_app
sh0 $T/rtrace_app $runs
ls $ROOT/build/rtrace/out/

exec $ROOT/scripts/rtrace/collect.sh
