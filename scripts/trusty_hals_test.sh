#!/bin/bash
# Test on the running device that Android's KeyMint and Gatekeeper are the trusted apps in
# Trusty (the device of scripts/s1_launch.sh with the set of scripts/trusty_hals_build.sh), in
# either configuration of that set: in the TEE ("tee"), or in the security VM ("vm": Trusty as
# a protected VM under pKVM, reached through the IAccessor services of its launcher; the VM
# keeps its files in the TEE's secure storage). The configuration is read from the device.
#
# Usage: scripts/trusty_hals_test.sh [--reboot]
#   --reboot   also restart the device with the PIN set and unlock it with the PIN: the PIN
#              is checked by Gatekeeper, and KeyMint accepts Gatekeeper's token to open the
#              user's storage. Adds a boot (two to three minutes).
# The test sets the PIN 1234 and removes it at the end. Exit 0 when every item passes.
set -u
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
REBOOT=0; [ "${1:-}" = "--reboot" ] && REBOOT=1
KM=android.hardware.security.keymint-service.trusty_tee
GK=android.hardware.gatekeeper-service.trusty
PIN=1234
fail=0
ok()  { echo "PASS  $*"; }
bad() { echo "FAIL  $*"; fail=1; }
sh0() { timeout "${T:-60}" $ADB shell "su 0 sh -c '$1'" 2>&1 | tr -d '\r'; }

$ADB get-state > /dev/null 2>&1 || $ROOT/cf/arm64/bin/adb connect 127.0.0.1:6620 > /dev/null 2>&1
[ "$(sh0 'getprop sys.boot_completed')" = "1" ] || { echo "the device is not up (adb 127.0.0.1:6620)"; exit 2; }
inst=$(ls -dt /var/tmp/cvd/$(id -u)/*/home/cuttlefish/instances/cvd-1 2>/dev/null | head -1)
# RPMB is the UFS device's unit, or with virtio disks a port with a program on the host behind it
if [ "$(sh0 'getprop ro.boot.boot_devices')" = "38100000.ufs" ]; then
  UFS=1; rpmb=$inst/msoc_rpmb/ufs_rpmb.img
else
  UFS=0; rpmb=$inst/msoc_rpmb/RPMB_DATA
fi

echo "== what Android runs"
sel=$(sh0 'grep -E "hardware.(keymint|gatekeeper) " /proc/bootconfig' | tr -d '"' | awk '{print $3}' | tr '\n' ' ')
case "$sel" in
  "none none ") CFG=vm ;;
  *) CFG=tee ;;
esac
echo "configuration: $CFG"
if [ $CFG = tee ]; then
  [ "$sel" = "com.android.hardware.gatekeeper.cf_remote com.android.hardware.keymint.rust_cf_remote " ] \
    && ok "HAL packages selected: $sel" || bad "HAL packages selected: $sel"
else
  ok "no KeyMint or Gatekeeper package selected (the security VM serves them)"
fi
check_proc() {   # service, program, domain, devices it has to hold open
  local svc=$1 prog=$2 dom=$3 devs=$4 pid exe lab fds d
  pid=$(sh0 "getprop init.svc_debug_pid.$svc")
  [ "$(sh0 "getprop init.svc.$svc")" = "running" ] && [ -n "$pid" ] || { bad "$svc is not running"; return; }
  exe=$(sh0 "readlink /proc/$pid/exe"); lab=$(sh0 "cat /proc/$pid/attr/current" | tr -d '\0')
  fds=$(sh0 "ls -l /proc/$pid/fd" | grep -o -E '/dev/(trusty-ipc-dev0|vport[0-9]+p[0-9]+|sg[0-9]+)' | sort -u | tr '\n' ' ')
  [ "$exe" = "$prog" ] || { bad "$svc runs $exe, not $prog"; return; }
  [ "$lab" = "u:r:$dom:s0" ] || { bad "$svc runs as $lab, not $dom"; return; }
  for d in $devs; do case " $fds" in *" $d "*) ;; *) bad "$svc does not hold $d open ($fds)"; return ;; esac; done
  ok "$svc: $exe, $dom, pid $pid, holds $fds"
}
if [ $CFG = tee ]; then
  check_proc vendor.keymint-rust       /odm/bin/hw/$KM        hal_keymint_default    "/dev/trusty-ipc-dev0"
  check_proc vendor.gatekeeper_default /odm/bin/hw/$GK        hal_gatekeeper_default "/dev/trusty-ipc-dev0"
  # the root of trust comes from the bootloader's TEE session (the HAL is built without
  # "nonsecure" and sends none); the last boot's line in the console log
  rot=$(grep -a -E '^tee: KeyMint (root of trust|refused)|^tee: no root of trust' "$inst/kernel.log" 2>/dev/null | tail -1)
  case "$rot" in
    "tee: KeyMint root of trust:"*) ok "the TEE's KeyMint took the root of trust from the bootloader (${rot#tee: KeyMint root of trust: })" ;;
    *) bad "the TEE's KeyMint did not get the root of trust from the bootloader: \"$rot\"" ;;
  esac
else
  KM=android.hardware.security.keymint-service.trusty_system_vm
  GK=trusty_security_vm_launcher
  check_proc trusty_security_vm_launcher /system_ext/bin/trusty_security_vm_launcher trusty_security_vm_launcher ""
  # an early VM: its manager is the launcher's own, not the one "vm list" asks
  vm=$(sh0 'ps -A -o LABEL,ARGS' | grep -E '^u:r:trusty_security_vm_launcher_early_virtmgr_crosvm:s0 crosvm_security_vm .* --cid 200 ')
  [ -n "$vm" ] && ok "the security VM runs (crosvm_security_vm, cid 200, protected)" \
    || bad "no security VM process with cid 200"
  acc=$(sh0 'service list' | grep -c -E 'android\.os\.IAccessor/(ICommService|IGatekeeper|IKeyMintDevice|IProvisioning|IRemotelyProvisionedComponent|ISecureClock)/security_vm_')
  [ "$acc" = 6 ] && ok "the launcher registered the six IAccessor services" || bad "IAccessor services: $acc of 6"
  st=$(sh0 'getprop init.svc.system.keymint-service.trusty_system_vm')
  echo "$st" | grep -q -E '^(running|stopped)$' && ok "the system_ext KeyMint HAL was started ($st; it sends the platform values and exits)" \
    || bad "the system_ext KeyMint HAL: \"$st\""
  # the VM's console goes to the kernel log through the launcher (stdio_to_kmsg)
  kl=$(sh0 'dmesg' 2>/dev/null; cat "$inst/kernel.log" 2>/dev/null)
  # (the VM's console interleaves its apps' lines: another app's text can sit between
  # "Setting hal_info to" and the value)
  echo "$kl" | grep -a -q 'km-in-vm:.*Setting hal_info to' \
    && ok "the KeyMint HAL sent the platform values to the VM's KeyMint (patch levels)" \
    || bad "the VM's KeyMint did not get the platform values from the HAL"
  # the root of trust comes from the bootloader through pvmfw's reference DT (/firmware/android);
  # the VM's KeyMint logs a warning when it cannot take it from there
  echo "$kl" | grep -a -q 'km-in-vm:.*failed to set boot info' \
    && bad "the VM's KeyMint did not take the root of trust from its device tree" \
    || ok "the VM's KeyMint took the root of trust from its device tree (bootloader, pvmfw)"
fi
if [ $UFS = 1 ]; then
  port=$(sh0 'ls /sys/class/scsi_device/0:0:0:49476/device/scsi_generic' | tail -1)
  [ "$port" = sg1 ] && ok "the UFS device's RPMB unit (0:0:0:49476) is /dev/$port" \
    || bad "the UFS device's RPMB unit is not sg1: \"$port\""
else
  port=$(sh0 'for p in /sys/class/virtio-ports/*; do [ "$(cat $p/name 2>/dev/null)" = rpmb0 ] && basename $p; done' | tail -1)
  [ -n "$port" ] && ok "the RPMB port \"rpmb0\" is /dev/$port" || bad "no virtio serial port named rpmb0"
fi
check_proc storageproxyd             /odm/bin/storageproxyd tee                    "/dev/trusty-ipc-dev0 /dev/$port"
other=$(sh0 'ps -A -o ARGS' | grep -E 'keymint|gatekeeper' | grep -v -E "$KM|$GK|^gatekeeperd|crosvm" | tr '\n' ' ')
[ -z "$other" ] && ok "no other KeyMint or Gatekeeper HAL process" || bad "other HAL processes: $other"
# Denials reach the kernel log only until logd's auditd takes over; after that only logcat has
# them. Known and left as they are (the stock policy is not changed): storageproxyd looks for
# the GSI marker in /metadata/gsi (not readable: taken as no GSI) and sets
# ro.vendor.trusty.storage.fs_ready (nothing on this device waits for it).
den=$(sh0 'dmesg; logcat -b all -d' | grep 'avc:  denied' \
  | grep -E 'scontext=u:r:(tee|hal_keymint_default|hal_gatekeeper_default|trusty_security_vm_launcher|hal_keymint_system|early_virtmgr[a-z_]*):' \
  | sed -E 's/.*denied  \{ ([a-z_ ]+) \} for .*comm="([^"]+)".*tcontext=u:[a-z_]+:([a-z_]+):s0 tclass=([a-z_]+).*/\2 \1 \3 \4/' | sort -u)
unknown=$(echo "$den" | grep -v -E '^storageproxyd (search gsi_metadata_file dir|write property_socket sock_file)$' | grep . | tr '\n' ';')
[ -z "$unknown" ] && ok "SELinux: no denial for the HAL programs (and the launcher and its VM manager) except the known ones of storageproxyd ($(echo "$den" | grep -c .) kinds: GSI marker, fs_ready property)" \
  || bad "SELinux denials for the HAL programs: $unknown"

echo "== KeyMint"
sh0 'keystore_cli_v2 delete --name=msoc_test' > /dev/null
out=$(T=120 sh0 'keystore_cli_v2 generate --name=msoc_test; keystore_cli_v2 get-chars --name=msoc_test')
hw=$(echo "$out" | awk '/^Hardware:/{h=1; next} /^Software:/{h=0} h' | tr '\n' ' ')
case "$hw" in *ALGORITHM*KEY_SIZE*ORIGIN*) ok "generated key: enforced by the secure side (ALGORITHM, KEY_SIZE, ORIGIN, ...)" ;;
              *) bad "generated key is not enforced by the secure side: $(echo "$out" | tr '\n' ' ' | cut -c1-200)" ;; esac
out=$(sh0 'keystore_cli_v2 sign-verify --name=msoc_test; keystore_cli_v2 delete --name=msoc_test')
echo "$out" | grep -q 'Verify: OK' && ok "sign and verify with the key" || bad "sign and verify: $(echo "$out" | tr '\n' ' ')"

echo "== Gatekeeper and secure storage"
m0=$(stat -c %Y "$rpmb" 2>/dev/null || echo 0); s0=$(sh0 'stat -c %s /data/vendor/ss/0')
out=$(sh0 "cmd lock_settings set-pin $PIN")
echo "$out" | grep -q "Pin set to" && ok "PIN set" || bad "PIN not set: $out"
out=$(sh0 "cmd lock_settings verify --old $PIN")
echo "$out" | grep -q "verified successfully" && ok "the PIN is accepted" || bad "the PIN is not accepted: $out"
out=$(sh0 "cmd lock_settings verify --old 9999")
echo "$out" | grep -q "didn't match" && ok "a wrong PIN is refused" || bad "a wrong PIN: $out"
out=$(sh0 "cmd lock_settings verify --old $PIN")
echo "$out" | grep -q "verified successfully" && ok "the PIN is accepted after the wrong one" || bad "the PIN after the wrong one: $out"
m1=$(stat -c %Y "$rpmb" 2>/dev/null || echo 0); s1=$(sh0 'stat -c %s /data/vendor/ss/0')
[ "$m1" -gt "$m0" ] && ok "the RPMB device on the host was written ($(stat -c %s "$rpmb") bytes)" \
  || bad "the RPMB data file on the host did not change ($rpmb)"
if [ $CFG = tee ]; then
  [ "${s1:-0}" -gt 0 ] && ok "Trusty's file in /data/vendor/ss: $s0 -> $s1 bytes" || bad "/data/vendor/ss/0 is empty"
fi

echo "== used at the same time"
out=$(T=400 sh0 '
( n=0; i=0; while [ $i -lt 10 ]; do keystore_cli_v2 generate --name=msoc_a$i > /dev/null 2>&1 && keystore_cli_v2 sign-verify --name=msoc_a$i 2>&1 | grep -q "Verify: OK" && n=$((n+1)); keystore_cli_v2 delete --name=msoc_a$i > /dev/null 2>&1; i=$((i+1)); done; echo a=$n ) &
( n=0; i=0; while [ $i -lt 10 ]; do keystore_cli_v2 generate --name=msoc_b$i > /dev/null 2>&1 && keystore_cli_v2 sign-verify --name=msoc_b$i 2>&1 | grep -q "Verify: OK" && n=$((n+1)); keystore_cli_v2 delete --name=msoc_b$i > /dev/null 2>&1; i=$((i+1)); done; echo b=$n ) &
( n=0; i=0; while [ $i -lt 10 ]; do cmd lock_settings verify --old '$PIN' 2>&1 | grep -q "verified successfully" && n=$((n+1)); i=$((i+1)); done; echo g=$n ) &
wait' | sort | tr '\n' ' ')
[ "$out" = "a=10 b=10 g=10 " ] && ok "two key loops and one PIN loop at once: 10/10 each" || bad "loops at once: $out"

if [ "$REBOOT" = "1" ]; then
  echo "== restart with the PIN set"
  log=$inst/logs/kernel.log; off=$(stat -c %s "$log"); t0=$(date +%s)
  $ADB reboot
  # the console log goes on across boots: only what comes after this point counts
  until tail -c +$((off + 1)) "$log" | tr -d '\r' | grep -a -q "processing action (sys.boot_completed=1)"; do
    sleep 5; [ $(( $(date +%s) - t0 )) -lt 900 ] || { bad "no boot completion within 900 s"; break; }
  done
  until [ "$(timeout 10 $ADB shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = "1" ]; do
    sleep 3; $ROOT/cf/arm64/bin/adb connect 127.0.0.1:6620 > /dev/null 2>&1
  done
  st=$(sh0 'am get-started-user-state 0')
  [ "$st" = "RUNNING_LOCKED" ] && ok "after the restart the user is locked ($st)" || bad "after the restart: $st"
  # the lock screen takes a while to accept keys after boot completion: try a few times
  st=$(T=300 sh0 "n=0; while [ \$n -lt 6 ]; do
         input keyevent 224; sleep 1; input keyevent 82; sleep 3; input text $PIN; sleep 1; input keyevent 66
         i=0; while [ \$i -lt 8 ]; do s=\$(am get-started-user-state 0); [ \"\$s\" = RUNNING_UNLOCKED ] && break; sleep 2; i=\$((i+1)); done
         [ \"\$s\" = RUNNING_UNLOCKED ] && break; n=\$((n+1)); done; echo \$s" | tail -1)
  [ "$st" = "RUNNING_UNLOCKED" ] && ok "the PIN unlocks the user's storage ($st)" || bad "after the PIN: $st"
fi

out=$(sh0 "cmd lock_settings clear --old $PIN")
echo "$out" | grep -q "Lock credential cleared" && ok "PIN removed" || bad "PIN not removed: $out"
[ "$fail" = "0" ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $fail
