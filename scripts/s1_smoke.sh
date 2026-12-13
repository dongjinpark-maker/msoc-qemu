#!/bin/bash
# S1 smoke test: run against an already running device (scripts/s1_launch.sh first).
# Checks: adb boot_completed -> launcher -> fastbootd -> bootloader fastboot -> reboot -> adb boot_completed.
# Exit code 0 only if every step passes. Takes about 5 minutes under TCG.
# Usage: scripts/s1_smoke.sh            (full run, reboots the device)
#        scripts/s1_smoke.sh --quick    (adb + launcher only, no reboot)
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
ADB_BIN=$ROOT/cf/arm64/bin/adb
S=127.0.0.1:6620
ADB="$ADB_BIN -s $S"
FB="$ROOT/cf/arm64/bin/fastboot -s tcp:127.0.0.1:6520"
# Bootloader fastboot. U-Boot listens on the guest's IPv6 link-local address, which the
# Cuttlefish proxy on port 6520 forwards to. The LK bootloader speaks IPv4 only and takes the
# device's address on the ethernet bridge (cvd-ebr), which the host reaches directly.
. $ROOT/scripts/qemu-wrap/config.sh 2>/dev/null
case "${BOOTLOADER_SELECT:-uboot}" in
  lk|tfa) FB_BL="$ROOT/cf/arm64/bin/fastboot -s tcp:192.168.98.3:5554" ;;
  *)      FB_BL="$FB" ;;
esac
QUICK=0; [ "$1" = "--quick" ] && QUICK=1
fail=0
T0=$(date +%s)
log()  { echo "$(date +%T) $*"; }
pass() { log "PASS  $1 ($2)"; }
bad()  { log "FAIL  $1 ($2)"; fail=1; }

# Seconds to wait for Android to boot. With pKVM active (msoc, kernel at EL2) the emulated
# guest runs through two translation stages and boots in about 7 minutes instead of 3.
BOOT_TIMEOUT=${BOOT_TIMEOUT:-900}

wait_adb_boot() {   # $1 = timeout seconds
  local start=$(date +%s)
  $ROOT/scripts/s1_adb_connect.sh > /dev/null 2>&1
  until [ "$(timeout 10 $ADB shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = "1" ]; do
    [ $(( $(date +%s) - start )) -gt "$1" ] && return 1
    $ADB_BIN disconnect $S > /dev/null 2>&1; timeout 10 $ADB_BIN connect $S > /dev/null 2>&1
    sleep 5
  done
  echo $(( $(date +%s) - start ))
}
wait_fb() {         # $1 = expected is-userspace value, $2 = timeout seconds, $3 = fastboot command
  local start=$(date +%s) out fb=${3:-$FB}
  while true; do
    out=$(timeout 8 $fb getvar is-userspace 2>&1 | head -1)
    echo "$out" | grep -q "is-userspace: $1" && { echo $(( $(date +%s) - start )); return 0; }
    [ $(( $(date +%s) - start )) -gt "$2" ] && return 1
    sleep 3
  done
}

# Modules of the boot list (scripts/vendor_boot_build.sh). Which vendor_boot the device was
# created with is read from the device: the bootloader passes the AVB digest of vendor_boot in
# bootconfig (ro.boot.vbmeta.vendor_boot.digest). The digest of the stock image: nothing to
# check. The digest of build/android: every module of its list has to be in /proc/modules.
# Any other digest: the device is from an older build of build/android, its list is not known.
check_autoload() {   # $1 = when
  local dev stock loaded k missing="" AUTOLOAD_KO="" AUTOLOAD_VENDOR_BOOT_DIGEST=""
  dev=$(timeout 10 $ADB shell getprop ro.boot.vbmeta.vendor_boot.digest 2>/dev/null | tr -d '\r')
  stock=$($ROOT/cf/arm64/bin/avbtool info_image --image $ROOT/cf/arm64/vendor_boot.img 2>/dev/null | awk '/Digest:/ {print $2}' | head -1)
  [ -f $ROOT/build/android/autoload.conf ] && . $ROOT/build/android/autoload.conf
  if [ -z "$dev" ]; then
    log "NOTE  modules loaded at boot, $1: not checked (the device does not report a vendor_boot digest)"
  elif [ "$dev" = "$stock" ]; then
    log "NOTE  modules loaded at boot, $1: nothing to check (stock vendor_boot)"
  elif [ "$dev" = "$AUTOLOAD_VENDOR_BOOT_DIGEST" ]; then
    loaded=$(timeout 20 $ADB shell 'su 0 cat /proc/modules' 2>/dev/null | cut -d' ' -f1)
    for k in $AUTOLOAD_KO; do
      k=$(basename $k .ko | tr - _)
      echo "$loaded" | grep -qx "$k" || missing="$missing $k"
    done
    [ -z "$missing" ] && pass "modules loaded at boot, $1" "$(echo $AUTOLOAD_KO | wc -w) of the boot list" \
                      || bad "modules loaded at boot, $1" "missing:$missing"
  else
    bad "modules loaded at boot, $1" "vendor_boot of the device (${dev:0:12}) is neither the stock one nor build/android: create the device again"
  fi
}

if s=$(wait_adb_boot $BOOT_TIMEOUT); then pass "adb boot_completed" "${s}s"; else bad "adb boot_completed" "timeout"; fi
check_autoload "first boot"

fp=$(timeout 10 $ADB shell getprop ro.build.fingerprint 2>/dev/null | tr -d '\r')
kr=$(timeout 10 $ADB shell uname -r 2>/dev/null | tr -d '\r')
[ -n "$fp" ] && pass "build fingerprint" "$fp" || bad "build fingerprint" "empty"
[ -n "$kr" ] && pass "kernel release" "$kr" || bad "kernel release" "empty"

focus=""
for i in 1 2 3 4 5 6 7 8; do
  timeout 20 $ADB shell 'input keyevent 82; wm dismiss-keyguard; input keyevent 3' > /dev/null 2>&1
  sleep 6
  focus=$(timeout 15 $ADB shell 'dumpsys window | grep mCurrentFocus | head -1' 2>/dev/null | tr -d '\r')
  echo "$focus" | grep -q "launcher3" && break
done
echo "$focus" | grep -q "launcher3" && pass "launcher in focus" "Launcher3" || bad "launcher in focus" "${focus:-none}"

if [ $QUICK -eq 0 ]; then
  timeout 20 $ADB reboot fastboot
  if s=$(wait_fb yes 300); then pass "fastbootd" "${s}s, $(timeout 8 $FB getvar product 2>&1 | head -1)"; else bad "fastbootd" "timeout"; fi
  timeout 20 $FB reboot bootloader > /dev/null 2>&1
  if s=$(wait_fb no 120 "$FB_BL"); then pass "bootloader fastboot" "${s}s, $(timeout 8 $FB_BL getvar version-bootloader 2>&1 | head -1)"; else bad "bootloader fastboot" "timeout"; fi
  timeout 20 $FB_BL reboot > /dev/null 2>&1
  sleep 10
  if s=$(wait_adb_boot $BOOT_TIMEOUT); then pass "reboot to Android" "${s}s"; else bad "reboot to Android" "timeout"; fi
  check_autoload "after reboot"
fi

log "RESULT $([ $fail -eq 0 ] && echo PASS || echo FAIL) total $(( $(date +%s) - T0 ))s"
exit $fail
