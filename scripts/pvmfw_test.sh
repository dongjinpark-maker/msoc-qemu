#!/bin/bash
# pvmfw from the bootloader (bootloader/app/exynos_main/boot/pvmfw.c) on a running device:
#   1. the hypervisor properties, `vm info`, the kernel's reserved region for pvmfw, and no
#      hypervisor.pvmfw.path (the development path is gone)
#   2. a protected Microdroid (vm run-microdroid --protected) through pvmfw up to its payload
#      ("Hello Microdroid"); pvmfw's console lines and the DICE lines of the guest
#   3. the same kernel and initrd once as signed and once with one byte changed: pvmfw starts
#      the first and refuses the second
# With the Secretkeeper HAL declared (ISecretkeeper/default) AVF hands its key to every protected
# VM, pvmfw checks it against the key the bootloader put in its reference DT, and Microdroid
# keeps its secrets in Secretkeeper: section 2 shows those lines too.
# Usage: scripts/pvmfw_test.sh   -> RESULT PASS/FAIL
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
D=/data/local/tmp/pvmfw_test
W=$(mktemp -d)
trap 'rm -rf "${W:?}"' EXIT
fail=0
sh0() { $ADB shell su 0 "$@" 2>&1 | tr -d '\r'; }

$ADB get-state > /dev/null 2>&1 || $ROOT/cf/arm64/bin/adb connect 127.0.0.1:6620 > /dev/null 2>&1
[ "$(sh0 getprop sys.boot_completed)" = 1 ] || { echo "device not booted" >&2; exit 2; }

echo "## 1. properties, vm info, kernel"
sh0 getprop | grep -E 'hypervisor'
sh0 /apex/com.android.virt/bin/vm info | head -2
echo "reserved-memory: $(sh0 ls /proc/device-tree/reserved-memory | tr '\n' ' ')"
[ -n "$(sh0 ls /proc/device-tree/reserved-memory | grep pkvm-guest-firmware)" ] || { echo "no reserved region for pvmfw"; fail=1; }
[ -z "$(sh0 getprop hypervisor.pvmfw.path)" ] || { echo "hypervisor.pvmfw.path is set"; fail=1; }
sk=$(sh0 service check android.hardware.security.secretkeeper.ISecretkeeper/default)
echo "$sk"

cat > $W/md.sh <<'EOF'
D=/data/local/tmp/pvmfw_test
rm -rf $D/md; mkdir -p $D/md/work
/apex/com.android.virt/bin/vm run-microdroid --protected --work-dir $D/md/work \
    --console $D/md/console.log --log $D/md/log.txt > $D/md/vm.out 2>&1 &
pid=$!
for i in $(seq 150); do
  grep -q -a "Hello Microdroid" $D/md/console.log 2>/dev/null && break
  kill -0 $pid 2>/dev/null || break
  sleep 2
done
echo "after $((i * 2)) s"
kill $pid 2>/dev/null; wait $pid 2>/dev/null
EOF
cat > $W/neg.sh <<'EOF'
D=/data/local/tmp/pvmfw_test
rm -rf $D/neg; mkdir -p $D/neg; cd $D/neg
cp /apex/com.android.virt/etc/fs/microdroid_kernel k_good
cp k_good k_bad
# one byte inside the kernel image (1 MiB in); the AVB footer stays as it is
b=$(dd if=k_bad bs=1 skip=1048576 count=1 2>/dev/null | od -An -tu1 | tr -d ' ')
printf "\\$(printf %03o $(( (b + 1) % 256 )))" | dd of=k_bad bs=1 seek=1048576 count=1 conv=notrunc 2>/dev/null
cmp k_good k_bad | head -1
for k in good bad; do
  cat > $k.json <<J
{"name":"pvmfw_$k","kernel":"$D/neg/k_$k",
 "initrd":"/apex/com.android.virt/etc/microdroid_initrd_debuggable.img",
 "platform_version":"~1.0","memory_mib":256,"protected":true}
J
  timeout 120 /apex/com.android.virt/bin/vm run --console $D/neg/$k.console $k.json > $k.out 2>&1
  echo "== $k: $(tail -1 $k.out)"
  grep -a -E "verif|Verif|ERROR\] [A-Z]|Starting payload" $k.console | head -4
done
EOF
sh0 mkdir -p $D
$ADB push -q $W/md.sh $W/neg.sh $D/

echo; echo "## 2. protected Microdroid"
sh0 sh $D/md.sh
sh0 cat $D/md/console.log > $W/console.log
sh0 cat $D/md/log.txt > $W/log.txt
grep -a -E '^\[(INFO|ERROR|WARN)' $W/console.log | head -14
grep -a -E 'Hello Microdroid' $W/console.log | head -1
grep -a -i -E 'dice' $W/log.txt | head -3
grep -a -i -E 'secretkeeper' $W/console.log $W/log.txt | cut -d: -f2- | head -6
grep -q -a "Hello Microdroid" $W/console.log || { echo "Microdroid did not reach its payload"; fail=1; }
grep -q -a "Successfully verified" $W/console.log || { echo "pvmfw did not verify the payload"; fail=1; }

echo; echo "## 3. tampered kernel"
sh0 sh $D/neg.sh | tee $W/neg.txt
grep -A3 '^== good' $W/neg.txt | grep -q 'Starting payload' || { echo "the signed kernel did not start"; fail=1; }
grep -A3 '^== bad' $W/neg.txt | grep -q 'Failed to verify' || { echo "the changed kernel was not refused"; fail=1; }

echo; [ $fail = 0 ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $fail
