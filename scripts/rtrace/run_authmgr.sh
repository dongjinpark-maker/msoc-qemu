#!/bin/bash
# Record how a trusted app of the security VM gets its connection to a trusted HAL of the TEE
# (AuthMgr): the VM is started again, then the first signing operation runs.
#
#   scripts/rtrace/run_authmgr.sh [cycles]          (default 1)
#
# Before: as for run.sh (the plugin loaded, the key of rtrace_app made by an earlier run.sh).
# Cycle n stops the security VM, its KeyMint HAL service and keystore2, then records
#   build/rtrace/out/run.1<n>.bin   the VM's start from its AuthMgr front end's first log line:
#                                   phase 1 (the VM's DICE chain) and the trusted apps' first
#                                   connections (rtrace_app vmboot)
#   build/rtrace/out/run.2<n>.bin   the first createOperation after the start: the VM's KeyMint
#                                   opens its storage connection through AuthMgr (phase 2)
# and collects the device files (collect.sh). keystore2 loses the keys it had unlocked when it is
# restarted: reboot the device afterwards.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
T=/data/local/tmp/rtrace
cycles=${1:-1}
sh0() { $ADB shell "su 0 sh -c '$*'" < /dev/null; }   # one command line, run by root's shell
wait_log() {   # <pattern> <tenths of a second>: until the kernel log has a line with the pattern
  sh0 "i=0; until dmesg | grep -q \"$1\"; do i=\$((i+1)); [ \$i -gt $2 ] && exit 1; usleep 100000; done"
}

sh0 mkdir -p $T
$ADB push -q $ROOT/build/rtrace/rtrace_app $T/
sh0 chmod 755 $T/rtrace_app
for n in $(seq 1 $cycles); do
  sh0 "stop keystore2; stop system.keymint-service.trusty_system_vm; stop trusty_security_vm_launcher"
  sh0 "while pidof crosvm_security_vm > /dev/null; do usleep 100000; done; dmesg -c > /dev/null"
  sh0 $T/rtrace_app vmboot 1$n
  sh0 start system.keymint-service.trusty_system_vm
  wait_log "Setting hal_info" 300
  sh0 start keystore2
  sh0 "until service check android.system.keystore2.IKeystoreService/default | grep -q \": found\"; do usleep 100000; done; usleep 3000000"
  sh0 $T/rtrace_app 1 2$n
  sh0 "dmesg | grep security_vm" > $ROOT/build/rtrace/out/vm.$n.log
done
ls $ROOT/build/rtrace/out/
exec $ROOT/scripts/rtrace/collect.sh
