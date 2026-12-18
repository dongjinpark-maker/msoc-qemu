#!/bin/bash
# Collect from the device what scripts/rtrace/analyze.py needs to name addresses:
#   build/rtrace/dev/    kallsyms, threads.txt, maps/<process>.<pid>.maps,
#                        lib/<device path> of the executable files in those maps
# The addresses are those of this boot (KASLR) and of the processes that run now (ASLR): collect
# after the recording, before a process of the record is restarted.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
D=$ROOT/build/rtrace/dev
T=/data/local/tmp/rtrace
sh0() { $ADB shell "su 0 sh -c '$*'" < /dev/null; }   # one command line, run by root's shell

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
