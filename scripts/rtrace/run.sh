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
#   build/rtrace/dev/                  kallsyms, threads.txt, maps/<process>.<pid>.maps,
#                                      lib/<device path> of the executable files in those maps
# The addresses are those of this boot (KASLR, ASLR): collect again after a reboot.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
D=$ROOT/build/rtrace/dev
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

rm -rf "${D:?}"
mkdir -p $D/maps $D/lib
k=$(sh0 cat /proc/sys/kernel/kptr_restrict | tr -d '\r')
sh0 "echo 0 > /proc/sys/kernel/kptr_restrict; cat /proc/kallsyms" > $D/kallsyms
sh0 "echo $k > /proc/sys/kernel/kptr_restrict"
sh0 ps -A -T -o PID,TID,NAME,CMD > $D/threads.txt
$ADB pull -q $T/app.maps $D/maps/rtrace_app.maps
for n in keystore2 crosvm_security_vm trusty_security_vm_launcher servicemanager \
         android.hardware.trusty.hwcryptohal-service storageproxyd; do
  for p in $(sh0 pidof $n | tr -d '\r'); do sh0 cat /proc/$p/maps > $D/maps/$n.$p.maps; done
done
cat $D/maps/*.maps | awk '$2 ~ /x/ && $6 ~ /^\// {print $6}' | sort -u | while read -r f; do
  mkdir -p "$D/lib$(dirname "$f")"
  sh0 cat "$f" > "$D/lib$f" 2>/dev/null || true
done
echo "collected: $(wc -l < $D/kallsyms) kernel symbols, $(ls $D/maps | wc -l) maps, $(find $D/lib -type f | wc -l) files"
