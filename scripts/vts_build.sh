#!/bin/bash
# Build VTS tests of the KeyMint and Gatekeeper HALs from the Android 17 release sources without an
# Android build (no VTS archive is published for this build, scripts/cts_fetch.sh has CTS only):
#   VtsAidlSharedSecretTargetTest   hardware/interfaces/security/sharedsecret/aidl/vts/functional
#   VtsHalGatekeeperTargetTest      hardware/interfaces/gatekeeper/aidl/vts/functional
# The tests as their Android.bp builds them: googletest of the Trusty tree, the VINTF test helper
# (system/libvintf/libaidlvintf_test_helper), the NDK backend of the HAL interfaces at the
# versions the "latest" defaults name (KeyMint V6, the others V1), the C++ backend of the package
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
rm -rf $OUT
mkdir -p $GEN/aidl/ndk $GEN/aidl/cpp $GEN/aidl/include $GEN/obj $GEN/devlibs

# AIDL: <lang> <api dir or source root> <version> [import dirs...]
aidl_gen() {
  local lang=$1 dir=$2 ver=$3 hash; shift 3
  local imports=() i
  for i in "$@"; do imports+=(-I "$i"); done
  if [ -f $dir/.hash ]; then hash=$(tail -1 $dir/.hash); else hash=notfrozen; fi
  # a frozen version is a whole directory under aidl_api; the current one is the source tree
  find $dir -path '*/aidl_api' -prune -o -name '*.aidl' -print | sort | while read -r f; do
    $AIDL --lang=$lang --structured --stability vintf --min_sdk_version $API --version $ver \
      --hash "$hash" -I $dir "${imports[@]}" -h $GEN/aidl/include -o $GEN/aidl/$lang $f
  done
}
SC=$SEC/secureclock/aidl/aidl_api/android.hardware.security.secureclock/1
aidl_gen ndk $SC 1
aidl_gen ndk $SEC/sharedsecret/aidl/aidl_api/android.hardware.security.sharedsecret/1 1
aidl_gen ndk $SEC/keymint/aidl 6 $SC                    # "latest": V6 (current, not frozen)
aidl_gen ndk $HI/gatekeeper/aidl/aidl_api/android.hardware.gatekeeper/1 1 $SEC/keymint/aidl $SC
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
  -I $TT/external/fmtlib/include"
COMMON="--target=$TARGET$API --sysroot=$SYSROOT -O2 -g0 -fPIE -DANDROID -DNDEBUG -UDEBUG
  -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -D_FORTIFY_SOURCE=3 -D_FILE_OFFSET_BITS=64
  -fno-exceptions -fno-strict-aliasing -funwind-tables -ffunction-sections -fdata-sections
  -fno-short-enums -ffp-contract=off -w"
CXX="$CLANG_DIR/bin/clang++ $COMMON -std=gnu++23 -fno-rtti -nostdinc++ -isystem $CLANG_DIR/include/c++/v1"

# objects: <name> <sources...> (compiled in parallel, into $GEN/obj/<name>/)
compile() {
  local name=$1; shift
  mkdir -p $GEN/obj/$name
  local pids=() s fail=0
  for s in "$@"; do
    $CXX $INC -c $s -o $GEN/obj/$name/$(echo ${s#$ROOT/} | tr / _).o &
    pids+=($!)
  done
  for s in "${pids[@]}"; do wait $s || fail=1; done
  [ $fail = 0 ] || { echo "compile of $name failed" >&2; exit 1; }
}
compile common $GT/googletest/src/gtest-all.cc $VINTF/libaidlvintf_test_helper/Vintf.cpp \
  $(find $GEN/aidl/ndk $GEN/aidl/cpp -name '*.cpp' | sort)
compile VtsAidlSharedSecretTargetTest $SEC/sharedsecret/aidl/vts/functional/SharedSecretAidlTest.cpp
compile VtsHalGatekeeperTargetTest $HI/gatekeeper/aidl/vts/functional/VtsHalGatekeeperTargetTest.cpp

cp $SYSLIBS/*.so $GEN/devlibs/
link() {   # <test>
  $CLANG_DIR/bin/clang++ --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -pie \
    -Wl,--gc-sections -Wl,--as-needed -nostdlib++ -o $GEN/$1 $GEN/obj/$1/*.o $GEN/obj/common/*.o \
    -L$GEN/devlibs -lbinder_ndk -lbinder -lvintf -lvendorsupport -lcrypto -lutils -lbase -lcutils \
    -llog -lc++ -ldl
  $CLANG_DIR/bin/llvm-strip -o $OUT/$1 $GEN/$1
  echo "$1: $(stat -c %s $OUT/$1) bytes, needs: $($CLANG_DIR/bin/llvm-readelf -d $OUT/$1 | awk '/NEEDED/ {gsub(/[][]/, "", $5); printf "%s ", $5}')"
}
link VtsAidlSharedSecretTargetTest
link VtsHalGatekeeperTargetTest
