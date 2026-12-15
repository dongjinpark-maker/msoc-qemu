#!/bin/bash
# Trusty as a protected VM payload (AVF), the way Android 17 packages it, without an AOSP build.
#
#   test      Trusty test VM (project vm-arm64-test-userdebug): unit tests of the VM to TEE path
#             (virtio-vsock over virtio-msg over FF-A) and of the trusted HALs in the TEE
#             (AuthMgr, secure storage, hwcrypto, device state); AOSP
#             packages/modules/Virtualization/guest/trusty/test_vm
#   security  security VM (project vm-arm64-security-userdebug): KeyMint, Gatekeeper and the
#             AuthMgr front end, with the trusted HALs of the TEE (storage, hwcrypto) reached
#             through AuthMgr; AOSP packages/modules/Virtualization/guest/trusty/security_vm
#
# Steps, as the Soong rules of that directory and of guest/trusty/security_vm/vm do them:
#   1. Trusty build of the project (scripts/trusty_build.sh, build/trusty-vm), raw lk.bin
#   2. AVB hash footer: test key avb_testkey_rsa4096 (the key the pvmfw of the Android build
#      trusts), partition name "boot", fixed salt, rollback index, and the properties pvmfw reads
#      (com.android.virt.cap, com.android.virt.name)
#   3. ELF for crosvm: the signed image as the only section of a static ELF
#      (trusty_vm_sections.ld, as tools/gen_signed_vm_assembly_file does it)
#   4. instance ID (tools/gen_instance_id_for_vm_with_trusted_hal) and the VM config for `vm run`
#   5. trusty-ut-ctrl (system/core/trusty/utils), the Android side test runner: connects to a
#      test port of the VM over vsock ("VSOCK:<cid>:0") and prints the result
#
# Usage: scripts/trusty_vm_build.sh test|security
#   test     -> build/trusty-vm/out/test/{trusty_test_vm.elf, trusty-test_vm-config.json,
#               trusty_test_vm_instance_id, trusty-ut-ctrl}; then scripts/trusty_vm_test.sh
#   security -> build/trusty-vm/out/security/{trusty_security_vm.elf, security_vm_instance_id,
#               security_vm-config.json (for a run by hand with `vm run`), trusty-ut-ctrl}
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
VIRT=$TT/packages/modules/Virtualization
TV=$VIRT/guest/trusty
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
TARGET=aarch64-linux-android35
AVBTOOL=$ROOT/src/avb/avbtool.py
KEY=$ROOT/src/avb/test/data/testkey_rsa4096.pem
WHAT=${1:-}

case $WHAT in
  test)
    PROJECT=vm-arm64-test-userdebug
    FILE=trusty_test_vm               # output name
    NAME=trusty_test_vm               # com.android.virt.name
    IDFILE=trusty_test_vm_instance_id
    # Android.bp: trusty_test_vm_salt, TRUSTY_TEST_VM_VERSION
    SALT=5ce3eab1a08540e1334c83f54b8608aa6c23feee6939693cac41441449c5a51f
    ROLLBACK=1
    CAP=trusty_security_vm
    IDCONF=$TV/test_vm/test_vm_instance_id_config.json
    VMCONF=$TV/test_vm/trusty-test_vm-config-arm64.json
    ;;
  security)
    PROJECT=vm-arm64-security-userdebug
    FILE=trusty_security_vm
    NAME=trusty_security_vm
    IDFILE=security_vm_instance_id
    # Android.bp: trusty_security_vm_salt = sha256("trusty_security_vm_salt"); the rollback index
    # is the platform security patch as a timestamp (TRUSTY_SECURITY_VM_VERSION), the value the
    # Android build put on its boot image
    SALT=75a71e967c1a1e0f805cca20465e7acf83e6a04e567a67c426d8b5a94f8d61c5
    ROLLBACK=$(sed -n 's/^avb_boot_add_hash_footer_args=.*--rollback_index \([0-9]*\).*/\1/p' \
      $ROOT/cf/arm64/misc_info.txt)
    [ -n "$ROLLBACK" ] || { echo "no rollback index in cf/arm64/misc_info.txt" >&2; exit 1; }
    CAP=trusty_security_vm
    IDCONF=$TV/security_vm/launcher/security_vm_instance_id_config.json
    VMCONF=
    ;;
  *) echo "usage: $0 test|security" >&2; exit 2 ;;
esac

for f in $CLANG_DIR/bin/clang $SYSROOT/usr/include/stdio.h $AVBTOOL $KEY $IDCONF ${VMCONF:-$IDCONF} \
    $TV/security_vm/vm/trusty_vm_sections.ld; do
  [ -e "$f" ] || { echo "missing: $f" >&2; exit 1; }
done

OUT=$ROOT/build/trusty-vm/out/$WHAT
GEN=$OUT/gen
rm -rf "$OUT"
mkdir -p "$GEN"

# 1. Trusty. The device build is a release (ro.board.api_frozen=true): its interfaces that are
# not frozen yet behave as their last frozen version, as Soong builds them
# (patches/trusty-hardware-interfaces: KeyMint V6 reports V5, as the HALs and the feature file)
RELEASE_AIDL_USE_UNFROZEN=false \
TRUSTY_OUT=$ROOT/build/trusty-vm "$ROOT/scripts/trusty_build.sh" $PROJECT > $GEN/trusty_build.log 2>&1 ||
  { tail -20 $GEN/trusty_build.log >&2; exit 1; }
cp $ROOT/build/trusty-vm/build-$PROJECT/lk.bin $GEN/$FILE.bin
echo "$PROJECT: lk.bin $(stat -c %s $GEN/$FILE.bin) bytes"

# 2. AVB hash footer
python3 -I $AVBTOOL add_hash_footer --image $GEN/$FILE.bin --partition_name boot \
  --dynamic_partition_size --key $KEY --algorithm SHA256_RSA4096 --salt $SALT \
  --rollback_index $ROLLBACK --prop com.android.virt.cap:$CAP --prop com.android.virt.name:$NAME

# 3. ELF
# gen_signed_vm_assembly_file.sh writes the bytes with "xxd -c 0 -i <file>", whose output differs
# between xxd versions (the host's adds a C declaration); .incbin puts the same bytes in the
# same section
cat > $GEN/$FILE.S <<EOF
.section .vm_payload_signed.bin, "ax"
.globl vm_payload_signed
vm_payload_signed:
.incbin "$GEN/$FILE.bin"
EOF
$CLANG_DIR/bin/clang --target=$TARGET -c $GEN/$FILE.S -o $GEN/$FILE.o
$CLANG_DIR/bin/ld.lld -T $TV/security_vm/vm/trusty_vm_sections.ld --no-gc-sections --build-id=none \
  -z max-page-size=4096 --pack-dyn-relocs=none -static -o $OUT/$FILE.elf $GEN/$FILE.o
echo "$FILE.elf: $(stat -c %s $OUT/$FILE.elf) bytes (rollback index $ROLLBACK)"

# 4. instance ID and VM config
python3 -I $TV/tools/gen_instance_id_for_vm_with_trusted_hal/gen_instance_id_for_vm_with_trusted_hal.py \
  -i $IDCONF -o $OUT/$IDFILE
if [ -n "$VMCONF" ]; then
  cp $VMCONF $OUT/trusty-test_vm-config.json
else
  # what the launcher asks for (security_vm_launcher.rc.template: 20 MiB, protected, TrustyVM
  # profile = one vCPU per host CPU), for a run by hand before the launcher is in place
  cat > $OUT/security_vm-config.json <<EOF
{
    "name": "security_vm",
    "kernel": "/data/local/tmp/security_vm/$FILE.elf",
    "platform_version": "1.0",
    "cpu_topology": "match_host",
    "memory_mib": 20,
    "instance_id": "/data/local/tmp/security_vm/$IDFILE",
    "protected": true
}
EOF
fi

# 5. trusty-ut-ctrl (flags of Soong's global config, as scripts/gatekeeper_storage_build.sh)
$CLANG_DIR/bin/clang --target=$TARGET --sysroot=$SYSROOT -O2 -fPIE -pie -std=gnu23 -DANDROID \
  -D_FORTIFY_SOURCE=3 -Wall -Werror -fuse-ld=lld -I $TT/system/core/trusty/libtrusty/include \
  -I $ROOT/src/a17/system/logging/liblog/include \
  $TT/system/core/trusty/utils/trusty-ut-ctrl/ut-ctrl.c $TT/system/core/trusty/libtrusty/trusty.c \
  -llog -o $GEN/trusty-ut-ctrl
$CLANG_DIR/bin/llvm-strip -o $OUT/trusty-ut-ctrl $GEN/trusty-ut-ctrl
echo "trusty-ut-ctrl: $(stat -c %s $OUT/trusty-ut-ctrl) bytes"
ls -la $OUT
