#!/bin/bash
# Build VTS tests of the KeyMint, RKP and Gatekeeper HALs from the Android 17 release sources without an
# Android build (no VTS archive is published for this build, scripts/cts_fetch.sh has CTS only):
#   VtsAidlSharedSecretTargetTest   hardware/interfaces/security/sharedsecret/aidl/vts/functional
#   VtsHalGatekeeperTargetTest      hardware/interfaces/gatekeeper/aidl/vts/functional
#   VtsAidlKeyMintTargetTest        hardware/interfaces/security/keymint/aidl/vts/functional
#   VtsHalRemotelyProvisionedComponentTargetTest   .../security/rkp/aidl/vts/functional
#   VtsAidlSecureClockTargetTest   (Rust) hardware/interfaces/security/secureclock/aidl/vts/functional
#   vts_kernel_encryption_test      test/vts-testcase/kernel/encryption: the encryption of /data as
#                                   the kernel and the storage controller do it, checked against
#                                   the disk's content (hardware-wrapped keys included)
# The Rust parts come from scripts/security_vm_android_build.sh vts, which this script runs first:
# the SecureClock test and the Rust half of hwtrust (DICE chain and CSR checks of the KeyMint and
# RKP tests). AuthTest's fallback to the HIDL Gatekeeper (devices without the AIDL one, before
# Android U) is compiled against a stand-in that finds no HIDL service
# (android/vts/hidl-gatekeeper); hidl-gen and libhidl are not built.
# The tests as their Android.bp builds them: googletest of the Trusty tree, the VINTF test helper
# (system/libvintf/libaidlvintf_test_helper), the NDK backend of the HAL interfaces at the
# versions the "latest" defaults name (KeyMint V6, built as on a frozen device: it reports V5; RKP
# V3, the others V1), the C++ backend of the package
# manager's native interface (packagemanager_aidl-cpp), linked against the system libraries of
# the device build (src/a17/device-libs/SYSTEM, scripts/keymint_hal_fetch.sh): the tests run as
# system programs from /data/local/tmp, as Tradefed runs VTS.
# Compilers: clang and libc++ headers of the Trusty tree, the NDK sysroot (as
# scripts/hwcrypto_hal_build.sh); aidl: scripts/aidl_build.sh.
#
# Usage: scripts/vts_build.sh   -> build/vts/<test>; run them with scripts/vts_run.sh
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
A17=$ROOT/src/a17
OUT=${VTS_OUT:-$ROOT/build/vts}
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
AIDL=$ROOT/build/aidl/aidl
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
API=35
TARGET=aarch64-linux-android
SYSLIBS=$A17/device-libs/SYSTEM/lib64
BINDER=$TT/frameworks/native/libs/binder
HI=$TT/hardware/interfaces
SEC=$HI/security
GT=$TT/external/googletest
VINTF=$A17/system/libvintf
GEN=$OUT/gen
for f in $CLANG_DIR/bin/clang++ $AIDL $SYSROOT/usr/include/stdio.h $SYSLIBS/libvintf.so $SYSLIBS/libbinder.so \
         $VINTF/libaidlvintf_test_helper/Vintf.cpp $A17/system/tools/hidl/metadata/include/hidl/metadata.h \
         $GT/googletest/src/gtest-all.cc; do
  [ -e $f ] || { echo "missing $f (scripts/keymint_hal_fetch.sh, scripts/trusty_fetch.sh, scripts/aidl_build.sh)" >&2; exit 1; }
done
$ROOT/scripts/security_vm_android_build.sh vts
SVM=${SVMA_OUT:-$ROOT/build/security-vm-android}/vts
HW=$SVM/hwtrust
HWT=$A17/tools/security/remote_provisioning/hwtrust/cxxbridge
rm -rf $OUT
mkdir -p $GEN/aidl/ndk $GEN/aidl/cpp $GEN/aidl/include $GEN/obj $GEN/devlibs
cp $SVM/VtsAidlSecureClockTargetTest $OUT/

# AIDL: <lang> <api dir or source root> <version> [import dirs...]. The interface's own root goes
# in with -N, its dependencies with -I, as Soong passes them. AIDL_PREVIOUS=<api dir of the last
# frozen version>: the current version is not frozen and the device is (a release,
# ro.board.api_frozen=true), so it is built as Soong builds it there and reports that version.
aidl_gen() {
  local lang=$1 dir=$2 ver=$3 hash; shift 3
  local imports=() i prev=()
  for i in "$@"; do imports+=(-I "$i"); done
  if [ -f $dir/.hash ]; then hash=$(tail -1 $dir/.hash); else hash=notfrozen; fi
  [ -z "${AIDL_PREVIOUS:-}" ] || prev=(--previous_api_dir=$AIDL_PREVIOUS --previous_hash=$(tail -1 $AIDL_PREVIOUS/.hash))
  # a frozen version is a whole directory under aidl_api; the current one is the source tree
  find $dir -path '*/aidl_api' -prune -o -name '*.aidl' -print | sort | while read -r f; do
    $AIDL --lang=$lang --structured --stability vintf --min_sdk_version $API --version $ver \
      --hash "$hash" "${prev[@]}" -N $dir "${imports[@]}" -h $GEN/aidl/include -o $GEN/aidl/$lang $f
  done
}
SC=$SEC/secureclock/aidl/aidl_api/android.hardware.security.secureclock/1
aidl_gen ndk $SC 1
aidl_gen ndk $SEC/sharedsecret/aidl/aidl_api/android.hardware.security.sharedsecret/1 1
AIDL_PREVIOUS=$SEC/keymint/aidl/aidl_api/android.hardware.security.keymint/5 \
  aidl_gen ndk $SEC/keymint/aidl 6 $SC                  # "latest": V6 (current, not frozen), reports V5
aidl_gen ndk $HI/gatekeeper/aidl/aidl_api/android.hardware.gatekeeper/1 1 $SEC/keymint/aidl $SC
aidl_gen ndk $SEC/rkp/aidl/aidl_api/android.hardware.security.rkp/3 3   # android.hardware.security.rkp-V3-ndk
# the package manager's native interface (packagemanager_aidl-cpp): C++, not structured
PM=$TT/frameworks/base/native/android/aidl
find $PM -name '*.aidl' | sort | while read -r f; do
  $AIDL --lang=cpp -I $PM -h $GEN/aidl/include -o $GEN/aidl/cpp $f
done
echo "aidl: $(find $GEN/aidl/ndk $GEN/aidl/cpp -name '*.cpp' | wc -l) sources"

INC="-I $GEN/aidl/include -I $BINDER/include -I $BINDER/ndk/include_cpp -I $BINDER/ndk/include_ndk
  -I $BINDER/ndk/include_platform -I $TT/system/core/libutils/include
  -I $TT/system/core/libutils/binder/include -I $TT/system/core/libcutils/include
  -I $TT/system/libbase/include -I $A17/system/logging/liblog/include
  -I $TT/system/core/libvendorsupport/include -I $TT/hardware/libhardware/include
  -I $GT/googletest/include -I $GT/googletest -I $VINTF/include
  -I $VINTF/libaidlvintf_test_helper/include -I $A17/system/tools/hidl/utils/include
  -I $A17/system/tools/hidl/metadata/include -I $TT/system/tools/aidl/metadata/include
  -I $TT/external/fmtlib/include -I $GT/googlemock/include -I $GT/googlemock
  -I $SEC/keymint/support/include -I $TT/system/keymaster/include -I $TT/system/keymaster
  -I $A17/system/libcppbor/include/cppbor -I $TT/external/boringssl/include
  -I $A17/external/jsoncpp/include -I $A17/external/avb -I $A17/system/fs/fs_mgr/include
  -I $A17/system/fs/fs_mgr/libfstab/include -I $TT/system/gatekeeper/include
  -I $ROOT/android/vts/hidl-gatekeeper -I $SEC/keymint/support/wrapped_key/include
  -I $A17/system/gsid/include -I $HW/include -I $HWT/include -I $TT/system/keymaster/ng/include
  -I $TT/system/core/libsystem/include"
COMMON="--target=$TARGET$API --sysroot=$SYSROOT -O2 -g0 -fPIE -DANDROID -DNDEBUG -UDEBUG
  -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -D_FORTIFY_SOURCE=3 -D_FILE_OFFSET_BITS=64
  -fno-exceptions -fno-strict-aliasing -funwind-tables -ffunction-sections -fdata-sections
  -fno-short-enums -ffp-contract=off -w"
CXX="$CLANG_DIR/bin/clang++ $COMMON -std=gnu++23 -fno-rtti -nostdinc++ -isystem $CLANG_DIR/include/c++/v1"
CC="$CLANG_DIR/bin/clang $COMMON -std=gnu11"

# objects: <name> <sources...> (compiled in parallel, into $GEN/obj/<name>/)
compile() {
  local name=$1; shift
  mkdir -p $GEN/obj/$name
  local pids=() s fail=0
  for s in "$@"; do
    case $s in
      *.c) $CC $INC $EXTRA -c $s -o $GEN/obj/$name/$(echo ${s#$ROOT/} | tr / _).o & ;;
      *)   $CXX $INC $EXTRA -c $s -o $GEN/obj/$name/$(echo ${s#$ROOT/} | tr / _).o & ;;
    esac
    pids+=($!)
  done
  for s in "${pids[@]}"; do wait $s || fail=1; done
  [ $fail = 0 ] || { echo "compile of $name failed" >&2; exit 1; }
}
EXTRA=
compile common $GT/googletest/src/gtest-all.cc $VINTF/libaidlvintf_test_helper/Vintf.cpp \
  $(find $GEN/aidl/ndk $GEN/aidl/cpp -name '*.cpp' | sort)
compile VtsAidlSharedSecretTargetTest $SEC/sharedsecret/aidl/vts/functional/SharedSecretAidlTest.cpp
compile VtsHalGatekeeperTargetTest $HI/gatekeeper/aidl/vts/functional/VtsHalGatekeeperTargetTest.cpp

# KeyMint and RKP (keymint_vts_defaults): keymint support and remote provisioning support, the
# parts of system/keymaster they use (libkeymaster_portable, libcppcose_rkp, the KeyMint utils of
# the latest HAL), libcppbor, libavb with its user-space part and libfstab (the bootloader state
# test reads the vbmeta), gmock, the test utilities (KeyMintAidlTestBase.cpp)
KM=$TT/system/keymaster
KMSRC="android_keymaster/android_keymaster.cpp android_keymaster/android_keymaster_messages.cpp
  android_keymaster/android_keymaster_utils.cpp android_keymaster/authorization_set.cpp
  android_keymaster/keymaster_enforcement.cpp android_keymaster/keymaster_tags.cpp
  android_keymaster/logger.cpp android_keymaster/operation.cpp android_keymaster/operation_table.cpp
  android_keymaster/pure_soft_secure_key_storage.cpp android_keymaster/remote_provisioning_utils.cpp
  android_keymaster/serializable.cpp key_blob_utils/auth_encrypted_key_blob.cpp
  key_blob_utils/integrity_assured_key_blob.cpp key_blob_utils/ocb_utils.cpp
  key_blob_utils/software_keyblobs.cpp km_openssl/aes_key.cpp km_openssl/aes_operation.cpp
  km_openssl/asymmetric_key.cpp km_openssl/asymmetric_key_factory.cpp km_openssl/attestation_record.cpp
  km_openssl/attestation_utils.cpp km_openssl/block_cipher_operation.cpp km_openssl/certificate_utils.cpp
  km_openssl/ckdf.cpp km_openssl/curve25519_key.cpp km_openssl/ec_key.cpp km_openssl/ec_key_factory.cpp
  km_openssl/ecdh_operation.cpp km_openssl/ecdsa_operation.cpp km_openssl/ecies_kem.cpp km_openssl/hkdf.cpp
  km_openssl/hmac.cpp km_openssl/hmac_key.cpp km_openssl/hmac_operation.cpp km_openssl/iso18033kdf.cpp
  km_openssl/kdf.cpp km_openssl/nist_curve_key_exchange.cpp km_openssl/openssl_err.cpp
  km_openssl/openssl_utils.cpp km_openssl/rsa_key.cpp km_openssl/rsa_key_factory.cpp
  km_openssl/rsa_operation.cpp km_openssl/software_random_source.cpp km_openssl/symmetric_key.cpp
  km_openssl/triple_des_key.cpp km_openssl/triple_des_operation.cpp km_openssl/wrapped_key.cpp
  cppcose/cppcose.cpp ng/KeyMintUtils.cpp"
AVB=$A17/external/avb
FSTAB=$A17/system/fs/fs_mgr/libfstab
EXTRA=-DKEYMASTER_NAME_TAGS
compile keymint_common $(for f in $KMSRC; do echo $KM/$f; done) \
  $SEC/keymint/support/remote_prov_utils.cpp $SEC/keymint/support/wrapped_key/wrapped_key.cpp \
  $A17/system/libcppbor/src/cppbor.cpp $A17/system/libcppbor/src/cppbor_parse.cpp \
  $FSTAB/fstab.cpp $FSTAB/boot_config.cpp $FSTAB/slotselect.cpp \
  $GT/googlemock/src/gmock-all.cc $SEC/keymint/aidl/vts/functional/KeyMintAidlTestBase.cpp \
  $HWT/hwtrust.cpp $HW/lib.rs.cpp $A17/external/rust/cxx/src/cxx.cc $HW/bssl_sys_staticfns.c
# libkeymint_support (support/Android.bp: built for KeyMint V4 to V6)
EXTRA="-DKEYMINT_HAL_V4 -DKEYMINT_HAL_V5 -DKEYMINT_HAL_V6"
compile kmsupport $SEC/keymint/support/{attestation_record,authorization_set,key_param_output,keymint_utils,openssl_utils}.cpp
mv $GEN/obj/kmsupport/*.o $GEN/obj/keymint_common/
# libavb (avb_sources, the BoringSSL crypto of Android user space, the POSIX sysdeps), libavb_ab and
# libavb_user, with the defines of their Android.bp (avb_defaults, libavb_user)
EXTRA="-DAVB_COMPILATION -DAVB_ENABLE_DEBUG -D_POSIX_C_SOURCE=199309L
  -DAVB_AB_I_UNDERSTAND_LIBAVB_AB_IS_DEPRECATED -I $AVB/libavb/boringssl"
compile avb $(for f in chain_partition_descriptor cmdline crc32 crypto descriptor footer hash_descriptor \
    hashtree_descriptor kernel_cmdline_descriptor mldsa property_descriptor rsa slot_verify util \
    vbmeta_image version sysdeps_posix; do echo $AVB/libavb/avb_$f.c; done) \
  $AVB/libavb/boringssl/mldsa.c $AVB/libavb/boringssl/sha.c $AVB/libavb_ab/avb_ab_flow.c \
  $AVB/libavb_user/avb_ops_user.cpp $AVB/libavb_user/avb_user_verification.c $AVB/libavb_user/avb_user_verity.c
mv $GEN/obj/avb/*.o $GEN/obj/keymint_common/
# AuthTest uses bionic's betoh32/betoh64 (sys/endian.h) without including it; with the
# platform's headers some other header brings it in
EXTRA="-include sys/endian.h"
compile VtsAidlKeyMintTargetTest $(for f in AttestKeyTest AuthTest BootloaderStateTest DeviceUniqueAttestationTest \
  KeyBlobUpgradeTest KeyMintTest MlDsaTest MlKemTest SecureElementProvisioningTest; do
    echo $SEC/keymint/aidl/vts/functional/$f.cpp; done)
EXTRA="-I $SEC/keymint/aidl/vts/functional"   # keymint_vts_defaults: libkeymint_vts_test_utils exports it
compile VtsHalRemotelyProvisionedComponentTargetTest $SEC/rkp/aidl/vts/functional/VtsRemotelyProvisionedComponentTests.cpp \
  $GT/googletest/src/gtest_main.cc   # cc_test links gtest_main unless the test has its own main

# The encryption test. Its libraries are static in the platform as well (libdm, libext4_utils,
# lz4, lzma, keystore2's interface). The NDK's kernel headers are older than the ioctls for
# wrapped keys: those two headers come from the device's kernel.
ENC=$A17/test/vts-testcase/kernel/encryption
KS2=$A17/system/hardware/interfaces/keystore2/aidl
DM=$A17/system/fs/fs_mgr/libdm
E4=$A17/system/extras/ext4_utils
LZMA=$A17/external/lzma/C
UAPI=$ROOT/src/kernel/common/include/uapi/linux
for f in $ENC/utils.cpp $DM/dm.cpp $E4/ext4_utils.cpp $LZMA/LzmaLib.c $A17/external/lz4/lib/lz4.c $UAPI/blk-crypto.h; do
  [ -e $f ] || { echo "missing $f (scripts/keymint_hal_fetch.sh, scripts/kernel_fetch.sh)" >&2; exit 1; }
done
mkdir -p $GEN/uapi/linux
ln -s $UAPI/blk-crypto.h $UAPI/fscrypt.h $GEN/uapi/linux/
aidl_gen ndk $KS2/aidl_api/android.system.keystore2/6 6 $SEC/keymint/aidl $SC
EXTRA="-I $GEN/uapi -I $DM/include -I $A17/system/fs/fs_mgr/libstorage_literals -I $E4/include
  -I $A17/external/lz4/lib -I $LZMA -I $ROOT/android/vts -DZ7_ST -D_7ZIP_ST -DKEYMINT_HAL_V4 -DKEYMINT_HAL_V5 -DKEYMINT_HAL_V6"
compile vts_kernel_encryption_test $ENC/*.cpp $GT/googletest/src/gtest_main.cc \
  $(find $GEN/aidl/ndk -path '*keystore2*' -name '*.cpp') \
  $DM/{dm,dm_table,dm_target,loop_control,utility}.cpp $E4/{ext4_utils,wipe,ext4_sb}.cpp \
  $A17/external/lz4/lib/lz4.c $LZMA/{Alloc,CpuArch,LzFind,LzmaDec,LzmaEnc,LzmaLib}.c

cp $SYSLIBS/*.so $GEN/devlibs/
link() {   # <test> [object set shared with other tests]
  local extra=()
  [ -n "${2:-}" ] && extra=($GEN/obj/$2/*.o $HW/libhwtrust_cxx_bridge.a)
  $CLANG_DIR/bin/clang++ --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -pie \
    -Wl,--gc-sections -Wl,--as-needed -nostdlib++ -o $GEN/$1 $GEN/obj/$1/*.o "${extra[@]}" \
    $GEN/obj/common/*.o -L$GEN/devlibs -lbinder_ndk -lbinder -lvintf -lvendorsupport -lcrypto \
    -ljsoncpp -lutils -lbase -lcutils -llog -lc++ -ldl
  $CLANG_DIR/bin/llvm-strip -o $OUT/$1 $GEN/$1
  echo "$1: $(stat -c %s $OUT/$1) bytes, needs: $($CLANG_DIR/bin/llvm-readelf -d $OUT/$1 | awk '/NEEDED/ {gsub(/[][]/, "", $5); printf "%s ", $5}')"
}
link VtsAidlSharedSecretTargetTest
link VtsHalGatekeeperTargetTest
link VtsAidlKeyMintTargetTest keymint_common
link VtsHalRemotelyProvisionedComponentTargetTest keymint_common
link vts_kernel_encryption_test keymint_common
