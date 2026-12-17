#!/bin/bash
# Build the attestation provisioning tools of the TEE's KeyMint (Android 17 release,
# system/core/trusty/keymaster) without an Android build:
#
#   trusty_keymaster_set_attestation_ids   puts the attestation IDs (brand, device, product,
#       serial, manufacturer, model, IMEI) into the KeyMint TA's secure storage; by default the
#       values of the device's properties
#   trusty_keymaster_set_attestation_key   puts attestation keys and their certificate chains
#       from a keybox XML file (the AOSP test keybox:
#       system/core/trusty/keymaster/set_attestation_key/keymaster_soft_attestation_keys.xml)
#
# Both talk to the TA's legacy port (com.android.trusty.keymaster) through /dev/trusty-ipc-dev0
# with libkeymaster_messages. Built the way their Android.bp builds them, with the compilers of
# the Trusty tree against the NDK r29 sysroot; libkeymaster_messages, libtrusty, libbase and libc++
# (and libutils' timer code) are linked in statically, libcrypto, libxml2 and liblog are the device's. They are factory tools:
# scripts/attestation_provision.sh pushes them to the device and runs them as root; they are not
# part of the images.
#
# The security VM's KeyMint is provisioned with keymint_provisioning_tool instead
# (system/core/trusty/keymint/provisioning, built by scripts/security_vm_android_build.sh).
#
# Usage: scripts/attestation_tools_build.sh  -> build/attestation-tools/
# Inputs: scripts/keymint_hal_fetch.sh (NDK sysroot, libxml2 headers, device libraries),
#         scripts/trusty_fetch.sh (compilers, system/keymaster, system/core, libbase, BoringSSL).
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
A17=$ROOT/src/a17
OUT=${ATT_TOOLS_OUT:-$ROOT/build/attestation-tools}
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
API=35
TARGET=aarch64-linux-android
NDKLIB=$SYSROOT/usr/lib/$TARGET
DEVLIBS=$A17/device-libs/SYSTEM/lib64
CORE=$TT/system/core
KMT=$CORE/trusty/keymaster
KM=$TT/system/keymaster
LIBBASE=$TT/system/libbase
GEN=$OUT/gen
for f in $CLANG_DIR/bin/clang $NDKLIB/libc++_static.a $DEVLIBS/libcrypto.so $DEVLIBS/libxml2.so \
         $A17/external/libxml2/include/libxml/xmlreader.h $KM/android_keymaster/serializable.cpp \
         $KMT/set_attestation_ids/set_attestation_ids.cpp $LIBBASE/logging.cpp; do
  [ -e $f ] || { echo "missing $f (scripts/keymint_hal_fetch.sh, scripts/trusty_fetch.sh)" >&2; exit 1; }
done
rm -rf "${GEN:?}"
mkdir -p $GEN/obj $GEN/devlibs

INC="-I $KMT/include -I $KM/include -I $TT/hardware/libhardware/include -I $CORE/trusty/libtrusty/include
  -I $CORE/libutils/include -I $CORE/libsystem/include -I $CORE/libcutils/include
  -I $LIBBASE/include -I $TT/external/fmtlib/include -I $A17/system/logging/liblog/include
  -I $TT/external/boringssl/src/include -I $A17/external/libxml2/include"
# the global flags of Soong in the release, as scripts/gatekeeper_storage_build.sh has them
COMMON="--target=$TARGET$API --sysroot=$SYSROOT -O2 -g0 -fPIE -DANDROID -DNDEBUG -UDEBUG
  -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__
  -D_FORTIFY_SOURCE=3 -D_FILE_OFFSET_BITS=64 -fno-exceptions -fno-strict-aliasing -funwind-tables
  -ffunction-sections -fdata-sections -fno-short-enums -ffp-contract=off
  -Wall -Wextra -Werror -Wno-error=deprecated-declarations -Wno-c23-extensions -Wno-c99-designator
  -Wno-unused -Wno-sign-compare -Wno-missing-field-initializers -Wno-deprecated-copy
  -Wno-zero-as-null-pointer-constant -Wno-deprecated-enum-enum-conversion
  -Wno-character-conversion -Wno-vla-cxx-extension -Wno-cast-function-type-mismatch"
CC="$CLANG_DIR/bin/clang $COMMON -std=gnu23"
CXX="$CLANG_DIR/bin/clang++ $COMMON -std=gnu++23"
pids=()
cc() {   # <group> <extra flags> <sources>...
  local g=$1 flags=$2 s o; shift 2
  mkdir -p $GEN/obj/$g
  for s in "$@"; do
    o=$GEN/obj/$g/$(basename ${s%.*}).o
    case $s in
      *.c) $CC $flags $INC -c $s -o $o & ;;
      *)   $CXX $flags $INC -c $s -o $o & ;;
    esac
    pids+=($!)
  done
}
# libkeymaster_messages (system/keymaster/Android.bp)
cc messages "-DKEYMASTER_NAME_TAGS -Wunused -Wno-error=unused-const-variable -Wno-error=unused-private-field" \
  $(for s in android_keymaster_messages android_keymaster_utils authorization_set keymaster_tags \
    logger serializable; do echo $KM/android_keymaster/$s.cpp; done)
cc base "" $(for s in file logging posix_strerror_r properties stringprintf strings threads; do
  echo $LIBBASE/$s.cpp; done)
cc trusty "" $CORE/trusty/libtrusty/trusty.c
cc utils "" $CORE/libutils/Timers.cpp     # systemTime() of the IPC code
cc ipc "" $KMT/ipc/trusty_keymaster_ipc.cpp
cc ids "" $KMT/set_attestation_ids/set_attestation_ids.cpp
cc key "" $KMT/set_attestation_key/set_attestation_key.cpp
fail=0
for p in "${pids[@]}"; do wait $p || fail=1; done
[ $fail = 0 ] || { echo "compile failed" >&2; exit 1; }
for g in messages base trusty utils ipc; do
  $CLANG_DIR/bin/llvm-ar rcs $GEN/lib$g.a $GEN/obj/$g/*.o
done

cp $DEVLIBS/libcrypto.so $DEVLIBS/libxml2.so $GEN/devlibs/
UNWIND=$(dirname "$(find $CLANG_DIR/lib/clang -path '*/aarch64/libunwind.a' | head -1)")
link() {   # <program> <objects>...
  local prog=$1; shift
  $CLANG_DIR/bin/clang++ --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -pie \
    -Wl,--gc-sections -Wl,--as-needed -nostdlib++ -o $GEN/$prog "$@" \
    $GEN/libipc.a $GEN/libmessages.a $GEN/libtrusty.a $GEN/libutils.a $GEN/libbase.a \
    $NDKLIB/libc++_static.a $NDKLIB/libc++abi.a -L$UNWIND -l:libunwind.a \
    -L$GEN/devlibs -lcrypto -lxml2 -llog -ldl
  $CLANG_DIR/bin/llvm-strip -o $OUT/$prog $GEN/$prog
  echo "$prog: $(stat -c %s $OUT/$prog) bytes, needs: $($CLANG_DIR/bin/llvm-readelf -d $OUT/$prog | awk '/NEEDED/ {gsub(/[][]/, "", $5); printf "%s ", $5}')"
}
link trusty_keymaster_set_attestation_ids $GEN/obj/ids/*.o
link trusty_keymaster_set_attestation_key $GEN/obj/key/*.o
cp $KMT/set_attestation_key/keymaster_soft_attestation_keys.xml $OUT/
