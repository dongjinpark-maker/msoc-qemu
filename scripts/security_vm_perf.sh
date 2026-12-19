#!/bin/bash
# Times of the security VM configuration, measured the same way before and after a change.
#
#   scripts/security_vm_perf.sh calls [n]      (default 20)
#       n createOperation / update / finish of an EC P-256 key through keystore2 (rtrace_app,
#       its marks do nothing without the plugin), then 3 x the time of
#       5 x (keystore_cli_v2 generate, sign-verify, delete)
#   scripts/security_vm_perf.sh vmstart [n]    (default 2)
#       n times: stop the security VM, its KeyMint HAL service and keystore2, start them again;
#       from the kernel log, the time from the launcher's start to the lines of the VM's start,
#       then the first and the second createOperation
#       keystore2 is restarted, so reboot the device afterwards.
#
# Device: 127.0.0.1:6620. Needs build/rtrace/rtrace_app (scripts/rtrace/build.sh app).
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
T=/data/local/tmp/rtrace
sh0() { $ADB shell "su 0 sh -c '$*'" < /dev/null; }   # one command line, run by root's shell
wait_log() {   # <pattern> <tenths of a second>: until the kernel log has a line with the pattern
  sh0 "i=0; until dmesg | grep -q \"$1\"; do i=\$((i+1)); [ \$i -gt $2 ] && exit 1; usleep 100000; done"
}
stats() {      # numbers on stdin: n, median, min, max
  sort -n | awk '{a[NR]=$1} END {if (NR) printf "n=%d median %.1f min %.1f max %.1f\n", NR, a[int((NR+1)/2)], a[1], a[NR]}'
}

sh0 mkdir -p $T
$ADB push -q $ROOT/build/rtrace/rtrace_app $T/ > /dev/null
sh0 chmod 755 $T/rtrace_app

case ${1:-} in
calls)
  n=${2:-20}
  sh0 $T/rtrace_app 2 1 > /dev/null          # the key exists, the connections are open
  out=$(sh0 $T/rtrace_app $n 1)
  for f in createOperation update finish; do
    echo -n "$f ms: "; echo "$out" | sed -n "s/.*$f \([0-9.]*\) ms.*/\1/p" | stats
  done
  echo "failed: $(echo "$out" | grep -c FAILED || true)"
  for i in 1 2 3; do
    sh0 "keystore_cli_v2 delete --name=perf0 > /dev/null 2>&1; true"
    s=$(date +%s%N)   # on the host: the device's shell has 32-bit arithmetic
    sh0 "i=0; while [ \$i -lt 5 ]; do keystore_cli_v2 generate --name=perf0 > /dev/null 2>&1 && keystore_cli_v2 sign-verify --name=perf0 > /dev/null 2>&1 && keystore_cli_v2 delete --name=perf0 > /dev/null 2>&1 || echo FAILED; i=\$((i+1)); done"
    echo "5 x generate, sign-verify, delete: $(( ($(date +%s%N) - s) / 1000000 )) ms"
  done
  ;;
vmstart)
  for c in $(seq 1 ${2:-2}); do
    sh0 "stop keystore2; stop system.keymint-service.trusty_system_vm; stop trusty_security_vm_launcher"
    sh0 "while pidof crosvm_security_vm > /dev/null; do usleep 100000; done; dmesg -c > /dev/null"
    sh0 start trusty_security_vm_launcher
    wait_log "Successfully authorized connection" 900
    sh0 start system.keymint-service.trusty_system_vm
    wait_log "Setting hal_info" 300
    sh0 start keystore2
    sh0 "until service check android.system.keystore2.IKeystoreService/default | grep -q \": found\"; do usleep 100000; done; usleep 3000000"
    first=$(sh0 $T/rtrace_app 1 1 | sed -n 's/.*createOperation \([0-9.]*\) ms.*/\1/p')
    second=$(sh0 $T/rtrace_app 1 1 | sed -n 's/.*createOperation \([0-9.]*\) ms.*/\1/p')
    sh0 dmesg | awk -v c=$c -v first="$first" -v second="$second" '
      function t() { s = $0; sub(/^\[ */, "", s); sub(/\].*/, "", s); return s * 1000 }
      /starting service .trusty_security_vm_launcher/ && !t0 { t0 = t() }
      /started VM/ && !a { a = t() }
      /Starting payload/ && !b { b = t() }
      /calling apps_init/ && !d { d = t() }
      /phase 1 succeeded/ && !e { e = t() }
      /Successfully authorized connection/ { n++; if (n == 1) f = t(); g = t() }
      /Setting hal_info/ && !h { h = t() }
      /security_vm: vm:/ { lines++; chars += length($0) - index($0, "vm: ") - 3 }
      END { printf "cycle %d, ms from the launcher start: VM started %.0f, payload %.0f, apps_init %.0f, phase 1 done %.0f, first authorized %.0f, last authorized %.0f (%d); console %d lines %d characters; createOperation first %s ms, second %s ms\n",
            c, a - t0, b - t0, d - t0, e - t0, f - t0, g - t0, n, lines, chars, first, second }'
  done
  echo "keystore2 was restarted: reboot the device"
  ;;
*)
  sed -n 2,13p "$0"; exit 1 ;;
esac
