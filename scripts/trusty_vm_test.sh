#!/bin/bash
# Trusty test VM on the device: a protected VM under pKVM that reaches the TEE (Trusty under
# Hafnium) over virtio-vsock over virtio-msg over FF-A. The tests are those of AOSP's
# packages/modules/Virtualization/guest/trusty/test_vm (VtsSeeHalTargetTest and
# VirtioVsockOverVirtioMsgFFATargetTest):
#
#   com.android.trusty.rust.authmgr_be_lib.test         AuthMgr back end library, inside the VM
#   com.android.trusty.rust.devicestate_test.test       device state service of the TEE
#   com.android.trusty.rust.hwcryptokey_test.test       hwcrypto key service of the TEE
#   com.android.trusty.rust.storage_unittest_aidl_vts.test  secure storage of the TEE (RPMB)
#   com.android.ipc-unittest.ctrl                       TIPC over vsock to the TEE's test server
#
# The three TEE services are reached through AuthMgr: the VM's AuthMgr front end authenticates
# the VM to the TEE with the DICE chain pvmfw handed over, then asks for a connection.
# trusty-ut-ctrl runs on Android and starts each test over vsock (VSOCK:<cid>:0).
#
# Needs: a running device (scripts/s1_launch.sh), scripts/pvmfw_build.sh,
#        scripts/trusty_vm_build.sh test, and the TEE built with the TIPC test server
#        (trusty/project/msoc-trusty-hafnium.mk).
# Usage: scripts/trusty_vm_test.sh   -> RESULT PASS/FAIL; VM console in
#        build/trusty-vm/out/test/console.log
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
OUT=$ROOT/build/trusty-vm/out/test
PVMFW=$ROOT/build/pvmfw/pvmfw_msoc.img
D=/data/local/tmp/trusty_test_vm
TESTS="com.android.trusty.rust.authmgr_be_lib.test com.android.trusty.rust.devicestate_test.test
com.android.trusty.rust.hwcryptokey_test.test com.android.trusty.rust.storage_unittest_aidl_vts.test
com.android.ipc-unittest.ctrl"

for f in $OUT/trusty_test_vm.elf $OUT/trusty-ut-ctrl $PVMFW; do
  [ -e "$f" ] || { echo "missing: $f" >&2; exit 1; }
done
$ADB get-state > /dev/null 2>&1 || $ROOT/cf/arm64/bin/adb connect 127.0.0.1:6620 > /dev/null 2>&1
[ "$($ADB shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')" = 1 ] ||
  { echo "device not booted" >&2; exit 1; }

# pvmfw on the development path: hypervisor.pvmfw.path can only come from a system partition's
# build.prop, so until system_ext carries it, root sets it after every boot
$ADB shell su 0 mkdir -p /data/local/tmp/pvmfw $D/logs
$ADB push -q $PVMFW /data/local/tmp/pvmfw/pvmfw_msoc.img
$ADB shell su 0 setprop hypervisor.pvmfw.path /data/local/tmp/pvmfw/pvmfw_msoc.img
for f in trusty_test_vm.elf trusty-test_vm-config.json trusty_test_vm_instance_id trusty-ut-ctrl; do
  $ADB push -q $OUT/$f $D/$f
done

cat > $OUT/run.sh <<EOF
D=$D
rm -f \$D/logs/console.log \$D/vm.out
# the VM stays a child of this shell so that it can be stopped at the end
timeout 3600 /apex/com.android.virt/bin/vm run --console \$D/logs/console.log \\
  --tee-services guest_ffa_tee_service \$D/trusty-test_vm-config.json > \$D/vm.out 2>&1 &
vmpid=\$!
cid=
for i in \$(seq 60); do
  cid=\$(sed -n 's/.* with CID \([0-9]*\),.*/\1/p' \$D/vm.out)
  [ -n "\$cid" ] && grep -q "Starting authmgr-fe event loop" \$D/logs/console.log 2>/dev/null && break
  sleep 2
done
echo "VM cid=\$cid"
for t in $(echo $TESTS); do
  timeout 600 \$D/trusty-ut-ctrl -D VSOCK:\$cid:0 \$t > \$D/logs/\$t.txt 2>&1
  echo "TEST \$t rc=\$? \$(grep -E '^\[  (PASSED|FAILED) +\]|tests ran' \$D/logs/\$t.txt | tr '\n' ' ')"
done
kill \$vmpid
wait \$vmpid 2>/dev/null
# vm's own virtmgr stops crosvm when vm goes away; give it a moment, then make sure
for i in \$(seq 10); do
  /apex/com.android.virt/bin/vm list | grep -q "cid: \$cid," || break
  sleep 1
done
/apex/com.android.virt/bin/vm list | grep -q "cid: \$cid," && kill -9 \$(pidof crosvm_VmRun) 2>/dev/null
for i in \$(seq 10); do
  /apex/com.android.virt/bin/vm list | grep -q "cid: \$cid," || break
  sleep 1
done
echo "VM cid \$cid still listed: \$(/apex/com.android.virt/bin/vm list | grep -c "cid: \$cid,")"
EOF
$ADB push -q $OUT/run.sh $D/run.sh
$ADB shell su 0 sh $D/run.sh | tee $OUT/result.txt
$ADB pull -q $D/logs/console.log $OUT/console.log

fail=0
for t in $TESTS; do
  grep -q "^TEST $t rc=0 " $OUT/result.txt || { echo "FAIL  $t"; fail=1; }
done
[ $fail = 0 ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $fail
