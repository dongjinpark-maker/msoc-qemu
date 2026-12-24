#!/bin/bash
# Regression check of the running device (adb 127.0.0.1:6620), in three sizes. The device's
# configuration (KeyMint and Gatekeeper in the TEE, or in the security VM) is read from it.
#
#   scripts/regress.sh sanity            about 2 minutes, no reboot
#       console log of this boot (no binder timeout, no panic of a Trusty kernel or app, no
#       refused vsock connection); 10 KeyMint calls and their median time against a limit;
#       scripts/trusty_hals_test.sh (KeyMint, Gatekeeper, PIN, use from several clients);
#       adb and the launcher (scripts/s1_smoke.sh --quick); IPC with the firmware of the
#       always-on sub-systems through the kernel's ESCA driver (scripts/ko_test.sh
#       msoc_esca_test, skipped if the test module is not built); pages keep their content while
#       they are swapped out, moved and protected (tests/mem/memstress.c, 20 s). Every mode ends
#       with a look for native crashes (new files in /data/tombstones)
#   scripts/regress.sh full              security VM configuration about 35 minutes, TEE about 20
#       sanity with trusty_hals_test.sh --reboot (the PIN opens the user's storage after a
#       reboot); scripts/pvmfw_test.sh; scripts/trusty_vm_test.sh; VTS: Gatekeeper, SharedSecret,
#       SecureClock, KeyMint, RKP
#   scripts/regress.sh boots [n]         n reboots (default 5), about 3.5 minutes each
#       each reboot is timed (scripts/boot_timeline.py) and has to reach sys.boot_completed and
#       the launcher; then the console log of that boot and one KeyMint key are checked. A boot
#       that does not finish stops the run: its console log is kept and the device is left as it
#       is, to be looked at.
#
# Options:
#   --boots N       after sanity or full, also N reboots as above
#   --launch vm|tee first remove the running device and create one in that configuration
#                   (scripts/s1_launch.sh, attestation keys, a reboot). About 8 minutes, and
#                   up to 5 more until the new device has settled for the timing of the calls.
#
# What is expected to fail and does not count:
#   - VTS RKP: the tests listed in rkp_known() below (DICE profile and chain, reports/pkvm_security_vm.md)
#   - VTS SecureClock compares a 50 - 170 ms round trip with a 100 ms allowance: run up to
#     three times, one success is enough
# A step whose files are not built (VTS, the test VM, rtrace_app) is skipped and named.
#
# Environment: REGRESS_CALL_MS   limit for the median createOperation (default: security VM
#                                170, TEE 25; the host's speed varies by about 30 %)
#              BOOT_TIMEOUT      seconds a reboot may take up to the launcher (default 600)
# Output: one line a step, RESULT PASS / FAIL, exit status 0 / 1 (2: no device). Every step's
# own output is in build/regress/<time>_<mode>/.
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
ADB_BIN=$ROOT/cf/arm64/bin/adb
ADB="$ADB_BIN -s 127.0.0.1:6620"
cd "$ROOT"

usage() { sed -n '2,38p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
MODE=; BOOTS=0; LAUNCH=
while [ $# -gt 0 ]; do
  case $1 in
    sanity|full) MODE=$1 ;;
    boots)       MODE=boots; BOOTS=5
                 case ${2:-} in ''|-*) ;; *[!0-9]*) usage ;; *) BOOTS=$2; shift ;; esac ;;
    --boots)     case ${2:-} in ''|*[!0-9]*) usage ;; esac; BOOTS=$2; shift ;;
    --launch)    case ${2:-} in vm|tee) LAUNCH=$2; shift ;; *) usage ;; esac ;;
    *)           usage ;;
  esac
  shift
done
[ -n "$MODE" ] || usage

OUT=$ROOT/build/regress/$(date +%Y%m%d_%H%M%S)_$MODE
mkdir -p "$OUT"
fail=0
sh0() { timeout "${T:-60}" $ADB shell "su 0 sh -c '$1'" < /dev/null 2>&1 | tr -d '\r'; }
note() { echo "$*" > "$OUT/.note"; }       # the step's one-line summary
run() {                                    # <name> <function> [arguments]: one step
  local name=$1 f t=$SECONDS rc; shift
  f="$OUT/$(echo "$name" | tr ' /' '__').txt"
  : > "$OUT/.note"
  "$@" > "$f" 2>&1; rc=$?
  case $rc in
    0)  printf 'PASS  %-26s %5d s  %s\n' "$name" $((SECONDS - t)) "$(cat "$OUT/.note")" ;;
    77) printf 'SKIP  %-26s          %s\n' "$name" "$(cat "$OUT/.note")" ;;
    *)  printf 'FAIL  %-26s %5d s  %s\n' "$name" $((SECONDS - t)) "$(cat "$OUT/.note")"
        echo "      output: ${f#$ROOT/}"; fail=1 ;;
  esac
  return $rc
}
wait_boot() {                              # until sys.boot_completed is 1, at most $1 seconds
  local end=$((SECONDS + $1))
  until [ "$(timeout 10 $ADB shell getprop sys.boot_completed < /dev/null 2> /dev/null | tr -d '\r')" = 1 ]; do
    [ $SECONDS -lt $end ] || return 1
    sleep 5
    $ADB get-state > /dev/null 2>&1 || scripts/s1_adb_connect.sh > /dev/null 2>&1
  done
}
settle() {                                 # until the guest's load average of the last minute is under 1.5
  local end=$((SECONDS + ${REGRESS_SETTLE_S:-480})) l
  while :; do
    l=$(timeout 10 $ADB shell cat /proc/loadavg < /dev/null 2> /dev/null | cut -d' ' -f1)
    awk -v x="${l:-99}" 'BEGIN {exit !(x < 1.5)}' && return 0
    [ $SECONDS -lt $end ] || return 1
    sleep 10
  done
}
console_log() { ls -dt /var/tmp/cvd/$(id -u)/*/home/cuttlefish/instances/cvd-1/logs/kernel.log 2> /dev/null | head -1; }
this_boot() {                              # the console log from the kernel's first line of this boot
  tac "$(console_log)" | awk '{print} /Booting Linux on physical CPU 0x0000000000/ {exit}' | tac
}
# Lines that have meant a broken boot: binder on Trusty giving up after its wait, a Trusty app
# or kernel stopping (in the TEE or in the security VM), the VM not taking Android's
# connections, Linux panicking.
BAD='TIMED_OUT|panicked at|panic \(caller|Unclean exit from critical app|dropping vsock connection request|Kernel panic'

# ---------------------------------------------------------------------------------- steps
t_log() {
  local n k
  this_boot > "$OUT/.boot.log"
  n=$(grep -a -c -E "$BAD" "$OUT/.boot.log")
  k=$(grep -a -c 'was not handed over' "$OUT/.boot.log")
  grep -a -E "$BAD" "$OUT/.boot.log" | cut -c1-300 | head -20
  if [ "$n" -gt 0 ]; then
    note "$n lines: $(grep -a -o -E "$BAD" "$OUT/.boot.log" | sort | uniq -c | awk '{printf "%s x %s; ", $1, substr($0, index($0, $2))}')"
    return 1
  fi
  note "no timeout, panic or refused connection; AuthMgr hand-over repeated $k times"
}
t_calls() {
  local out med limit t=$SECONDS w=
  [ -x build/rtrace/rtrace_app ] || { note "build/rtrace/rtrace_app is not built (scripts/rtrace/build.sh app)"; return 77; }
  # a device that has just booted is still busy (about five minutes after sys.boot_completed)
  # and its calls take up to twice as long
  settle || echo "the device's load average stayed above 1.5"
  [ $((SECONDS - t)) -lt 15 ] || w=", after $((SECONDS - t)) s for the device to settle"
  out=$(scripts/security_vm_perf.sh calls 10 2>&1); echo "$out"
  med=$(echo "$out" | sed -n 's/^createOperation ms: .*median \([0-9.]*\).*/\1/p')
  limit=${REGRESS_CALL_MS:-$([ $CFG = vm ] && echo 170 || echo 25)}
  [ -n "$med" ] || { note "no result"; return 1; }
  note "createOperation median $med ms (limit $limit), 5 keys $(echo "$out" | sed -n 's/^5 x .*: \([0-9]*\) ms/\1/p' | sort -n | sed -n 2p) ms$w"
  echo "$out" | grep -q '^failed: 0$' || { note "calls failed: $(echo "$out" | grep '^failed:')"; return 1; }
  echo "$out" | grep -v '^failed:' | grep -q FAIL && { note "a keystore_cli_v2 command failed"; return 1; }
  awk -v m="$med" -v l="$limit" 'BEGIN {exit !(m <= l)}' || { note "createOperation median $med ms is over the limit of $limit ms"; return 1; }
}
t_script() {                               # <script> [arguments]: a test that prints RESULT PASS / FAIL
  local out n
  out=$("$@" 2>&1); local rc=$?; echo "$out"
  n=$(echo "$out" | grep -a -c '^PASS')
  [ "$n" = 0 ] && note "$(echo "$out" | grep -a '^RESULT' | tail -1)" || note "$n items passed, $(echo "$out" | grep -a -c '^FAIL') failed"
  echo "$out" | grep -a -q 'RESULT PASS' && [ $rc = 0 ]
}
t_launcher() {
  local out
  out=$(scripts/s1_smoke.sh --quick 2>&1); local rc=$?; echo "$out"
  note "$(echo "$out" | grep -a -c 'PASS') items passed, $(echo "$out" | grep -a -c 'FAIL') failed"
  return $rc
}
t_esca() {
  [ -e build/modules/msoc_esca_test/msoc_esca_test.ko ] && [ -e build/apps/msoc_esca_test ] ||
    { note "the test module is not built (scripts/ko_build.sh, scripts/app_build.sh)"; return 77; }
  local out
  out=$(scripts/ko_test.sh msoc_esca_test 2>&1); local rc=$?; echo "$out"
  note "$(echo "$out" | grep -a -c '^ *PASS') items passed, $(echo "$out" | grep -a -c '^ *FAIL') failed; $(echo "$out" | sed -n 's/.*phy0: loopback.*, \([0-9]* \/ [0-9]* \/ [0-9]*\) us.*/loopback \1 us (min \/ mean \/ max)/p')"
  echo "$out" | grep -a -q '^RESULT PASS' && [ $rc = 0 ]
}
t_memory() {
  local b=build/apps/memstress out
  [ $b -nt tests/mem/memstress.c ] ||
    { mkdir -p build/apps && aarch64-linux-gnu-gcc -static -O2 -pthread -o $b tests/mem/memstress.c; } || return
  $ADB push $b /data/local/tmp/ < /dev/null > /dev/null || return
  out=$(T=120 sh0 '/data/local/tmp/memstress -s 20 -p 2 -t 3 -m 8'); echo "$out"
  note "$(echo "$out" | sed -n 's/.* s: \([0-9]*\) pages checked.*/\1 pages checked/p'), $(echo "$out" | grep '^bad pages')"
  echo "$out" | grep -q '^RESULT PASS'
}
tombstones() { sh0 'stat -c "%n %Y" /data/tombstones/*.pb 2> /dev/null' | sort; }
t_crashes() {                              # native crashes since the start of this script
  local f new
  tombstones | comm -13 "$OUT/.tombstones" - > "$OUT/.new"
  new=$(wc -l < "$OUT/.new")
  while read -r f _; do
    f=${f%.pb}; echo "--- $f"
    sh0 "cat $f" | tee "$OUT/$(basename "$f").txt" | sed -n '1,/^backtrace/p' | head -40
  done < "$OUT/.new"
  [ "$new" = 0 ] && note "no new tombstone" ||
    { note "$new new: $(sed -n 's/^Cmdline: //p' "$OUT"/tombstone_*.txt | sort | uniq -c | awk '{printf "%s x %s; ", $1, $2}')"; return 1; }
}
t_vmtest() {
  [ -e build/trusty-vm/out/test/trusty_test_vm.elf ] && [ -e build/trusty-vm/out/test/trusty-ut-ctrl ] ||
    { note "the test VM is not built (scripts/trusty_vm_build.sh test)"; return 77; }
  local out
  out=$(scripts/trusty_vm_test.sh 2>&1); local rc=$?; echo "$out"
  note "$(echo "$out" | grep -a '^TEST' | sed -E 's/.*\] ([0-9]+) tests ran.*/\1/' | tr '\n' ' ')tests ran"
  echo "$out" | grep -a -q 'RESULT PASS' && [ $rc = 0 ]
}
vts_built() { [ -e "build/vts/$1" ] || { note "not built (scripts/vts_build.sh)"; return 77; }; }
t_vts() {                                  # <test>: no failed test
  vts_built "$1" || return
  local out
  out=$(VTS_TIMEOUT=14400 scripts/vts_run.sh "$1" 2>&1 | tail -1); echo "$out"
  note "$(echo "$out" | sed -n -E 's/.*\[  PASSED  \] ([0-9]+) tests?.*/\1 passed/p')$(echo "$out" | sed -n -E 's/.*\[  SKIPPED \] ([0-9]+) tests?.*/, \1 skipped/p')$(echo "$out" | sed -n -E 's/.*\[  FAILED  \] ([0-9]+) tests?.*/, \1 failed/p')"
  echo "$out" | grep -q '(rc 0)'
}
t_secureclock() {
  vts_built VtsAidlSecureClockTargetTest || return
  local i out
  for i in 1 2 3; do
    out=$(scripts/vts_run.sh VtsAidlSecureClockTargetTest 2>&1 | tail -1); echo "$out"
    grep -a 'Test failed' build/vts/results/VtsAidlSecureClockTargetTest.txt | cut -c1-200
    echo "$out" | grep -q '(rc 0)' && { note "passed in run $i of 3"; return 0; }
  done
  note "failed three times"; return 1
}
rkp_known() {                              # the RKP tests that fail in this configuration
  echo NonParameterizedTests.equalUdsPubInDiceCertChainForAvfAndPrimaryKeyMintInstances
  echo NonParameterizedTests.verifyDiceIsImplementedWhenRequired
  [ $CFG = vm ] || return 0
  echo NonParameterizedTests.KeyMintInVmHasTrailingRkpVmMarkers
  echo NonParameterizedTests.unlockedBootloaderStatesImpliesNonNormalKeyMintInAVmDiceChain
  local t
  for t in EmptyRequest NonEmptyRequest NonEmptyRequestMultipleKeys NonEmptyRequestReproducible; do
    echo PerInstance/CertificateRequestV2Test.$t/0_android_hardware_security_keymint_IRemotelyProvisionedComponent_default
  done
}
t_rkp() {
  local t=VtsHalRemotelyProvisionedComponentTargetTest r new
  vts_built $t || return
  scripts/vts_run.sh $t 2>&1 | tail -1
  r=build/vts/results/$t.txt
  grep -a -q -E '^\[==========\] [0-9]+ tests? from .* ran' $r || { note "the test did not finish"; return 1; }
  grep -a -E '^\[  FAILED  \] [A-Za-z]' $r | sed -E 's/^\[  FAILED  \] //; s/,? .*//' | sort -u > "$OUT/.rkp.failed"
  new=$(rkp_known | sort -u | comm -23 "$OUT/.rkp.failed" -)
  echo "failed: $(wc -l < "$OUT/.rkp.failed"), of them not in the known list:"; echo "$new"
  note "$(grep -a -E '^\[  PASSED  \]' $r | sed -E 's/.*\] ([0-9]+) .*/\1/') passed, $(wc -l < "$OUT/.rkp.failed") failed, all of them known"
  [ -z "$new" ] || { note "new failures: $(echo "$new" | tr '\n' ' ' | cut -c1-200)"; return 1; }
}
t_boot() {                                 # <i>: one timed reboot
  local i=$1 f="$OUT/boot_$1.txt" done zyg lch n k
  python3 scripts/boot_timeline.py --timeout "${BOOT_TIMEOUT:-600}" --out "$f" > /dev/null 2>&1
  this_boot > "$OUT/.boot.log"
  done=$(sed -n 's/^reboot command -> sys.boot_completed: *\([0-9.]*\) s.*/\1/p' "$f")
  lch=$(sed -n 's/^reboot command -> launcher in focus: *\([0-9.]*\) s.*/\1/p' "$f")
  zyg=$(awk '/init: starts zygote/ {print $4; exit}' "$f")
  n=$(grep -a -c -E "$BAD" "$OUT/.boot.log"); k=$(grep -a -c 'was not handed over' "$OUT/.boot.log")
  echo "${zyg:--} ${done:--} ${lch:--} $k" >> "$OUT/.boots"
  if [ -z "$done" ] || [ -z "$lch" ]; then
    cp "$OUT/.boot.log" "$OUT/stalled_boot_$i.log"
    echo "--- lines of the kind that have meant a broken boot"; grep -a -E "$BAD" "$OUT/.boot.log" | cut -c1-300 | head -20
    echo "--- the security VM's last lines"; grep -a 'security_vm' "$OUT/.boot.log" | tail -8 | cut -c1-300
    echo "--- the log's last lines"; tail -5 "$OUT/.boot.log" | cut -c1-300
    note "$([ -z "$done" ] && echo "sys.boot_completed not reached" || echo "completed at $done s, launcher not in focus") in ${BOOT_TIMEOUT:-600} s; console log of the boot: ${OUT#$ROOT/}/stalled_boot_$i.log"
    return 3
  fi
  note "zygote $zyg s, completed $done s, launcher $lch s; hand-over repeated $k times"
  [ "$n" = 0 ] || { grep -a -E "$BAD" "$OUT/.boot.log" | cut -c1-300 | head -20; note "completed at $done s, but $n lines of timeout or panic in the console log"; return 1; }
  T=120 sh0 'keystore_cli_v2 delete --name=regress0 > /dev/null 2>&1; keystore_cli_v2 generate --name=regress0 > /dev/null 2>&1 && keystore_cli_v2 sign-verify --name=regress0 > /dev/null 2>&1 && keystore_cli_v2 delete --name=regress0 > /dev/null 2>&1 && echo KEY-OK' | grep -q KEY-OK ||
    { note "completed at $done s, but a KeyMint key could not be made, used and deleted"; return 1; }
}
stats() { sort -n | awk '{a[NR] = $1} END {if (NR) printf "%.1f / %.1f / %.1f", a[1], a[int((NR + 1) / 2)], a[NR]; else printf "-"}'; }

# ---------------------------------------------------------------------------------- device
T0=$SECONDS
if [ -n "$LAUNCH" ]; then
  echo "launch: $LAUNCH configuration (the running device is removed)"
  {
    scripts/s1_stop.sh
    if [ $LAUNCH = vm ]; then MSOC_TRUSTY_HALS_OUT=$ROOT/build/android-secvm scripts/s1_launch.sh; else scripts/s1_launch.sh; fi
    scripts/s1_adb_connect.sh
    wait_boot 900 && scripts/attestation_provision.sh && $ADB reboot && sleep 20 && wait_boot 900
  } > "$OUT/launch.txt" 2>&1 || { echo "FAIL  launch (output: ${OUT#$ROOT/}/launch.txt)"; echo "RESULT FAIL"; exit 2; }
  printf 'PASS  %-26s %5d s\n' launch $((SECONDS - T0))
fi
$ADB get-state > /dev/null 2>&1 || $ADB_BIN connect 127.0.0.1:6620 > /dev/null 2>&1
[ "$(sh0 'getprop sys.boot_completed')" = 1 ] || { echo "the device is not up (adb 127.0.0.1:6620)"; echo "RESULT FAIL"; exit 2; }
case "$(sh0 'grep -E "hardware.(keymint|gatekeeper) " /proc/bootconfig' | tr -d '"' | awk '{print $3}' | tr '\n' ' ')" in
  "none none ") CFG=vm ;;
  *)            CFG=tee ;;
esac
[ -z "$LAUNCH" ] || [ "$LAUNCH" = $CFG ] || { echo "the device is in the $CFG configuration, not $LAUNCH"; echo "RESULT FAIL"; exit 2; }
echo "configuration: $([ $CFG = vm ] && echo "security VM" || echo TEE), $MODE$([ $BOOTS -gt 0 ] && [ $MODE != boots ] && echo " + $BOOTS boots"), output in ${OUT#$ROOT/}"

# ---------------------------------------------------------------------------------- run
tombstones > "$OUT/.tombstones"
run "console log" t_log
if [ $MODE != boots ]; then
  run "KeyMint calls" t_calls
  if [ $MODE = full ]; then
    run "trusty_hals_test --reboot" t_script scripts/trusty_hals_test.sh --reboot
  else
    run "trusty_hals_test" t_script scripts/trusty_hals_test.sh
  fi
  run "launcher" t_launcher
  run "ESCA IPC" t_esca
  run "memory" t_memory
fi
if [ $MODE = full ]; then
  run "pvmfw_test" t_script scripts/pvmfw_test.sh
  run "trusty_vm_test" t_vmtest
  run "VTS Gatekeeper" t_vts VtsHalGatekeeperTargetTest
  run "VTS SharedSecret" t_vts VtsAidlSharedSecretTargetTest
  run "VTS SecureClock" t_secureclock
  run "VTS KeyMint" t_vts VtsAidlKeyMintTargetTest
  run "VTS RKP" t_rkp
  run "console log, after" t_log
fi
if [ $BOOTS -gt 0 ]; then
  for i in $(seq 1 $BOOTS); do
    run "boot $i of $BOOTS" t_boot $i
    [ $? = 3 ] && { echo "      stopped: the device is left as it is"; break; }
  done
  if [ -s "$OUT/.boots" ]; then
    echo "boots: $(wc -l < "$OUT/.boots"), min / median / max s: zygote $(awk '$1 != "-" {print $1}' "$OUT/.boots" | stats)," \
         "completed $(awk '$2 != "-" {print $2}' "$OUT/.boots" | stats), launcher $(awk '$3 != "-" {print $3}' "$OUT/.boots" | stats);" \
         "hand-over repeated in $(awk '$NF > 0' "$OUT/.boots" | wc -l)"
  fi
fi
run "native crashes" t_crashes
rm -f "$OUT"/.tombstones "$OUT"/.new "$OUT"/.note "$OUT"/.boot.log "$OUT"/.rkp.failed "$OUT"/.boots
echo "RESULT $([ $fail = 0 ] && echo PASS || echo FAIL)  ($(( (SECONDS - T0) / 60 )) min $(( (SECONDS - T0) % 60 )) s)"
exit $fail
