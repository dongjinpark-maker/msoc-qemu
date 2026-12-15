#!/bin/bash
# The TEE hwcrypto HAL of Android 17, built without an Android build:
#   android.hardware.trusty.hwcryptohal-service  (hardware/interfaces/security/see/hwcrypto/default)
#
# It serves IHwCryptoKey/default and, with ro.vendor.trusty.hwcryptohal.register_shared_secret,
# ISharedSecret/hwcrypto, by passing the calls to the hwcrypto service of the TEE (Trusty under
# Hafnium) over binder RPC on a Trusty IPC channel. Keystore negotiates the shared secret through
# ISharedSecret/hwcrypto; with KeyMint and Gatekeeper in the security VM, that secret is the key
# of their auth tokens, which the VM gets from the TEE's hwcrypto
# (Android 17 device/generic/trusty: com.android.hardware.security.see.hwcrypto.trusty_tee.shared_secret).
#
# Unlike the other HALs built here, this one uses C++ libbinder (binder RPC for the TEE
# connection, libbinder_trusty), whose objects cross into the device's libbinder.so. So it is
# compiled against the platform's libc++ headers (namespace std::__1, the ones of the clang of
# the tree; the NDK's are std::__ndk1) and linked against the device's vendor libbinder.so,
# libutils.so, libbase.so, libcutils.so and libc++.so (scripts/keymint_hal_fetch.sh), and the
# system libbinder_ndk.so; the AIDL code of both backends (ndk for the services, cpp for the
# TEE connection) and libbinder_trusty, libtrusty are built in.
#
# Usage: scripts/hwcrypto_hal_build.sh -> build/hwcrypto-hal/android.hardware.trusty.hwcryptohal-service
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
A17=$ROOT/src/a17
OUT=${HWCRYPTO_OUT:-$ROOT/build/hwcrypto-hal}
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
AIDL=$ROOT/build/aidl/aidl
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
API=35
TARGET=aarch64-linux-android
NDKLIB=$SYSROOT/usr/lib/$TARGET
SYSLIBS=$A17/device-libs/SYSTEM/lib64
VENLIBS=$A17/device-libs/VENDOR/lib64
BINDER=$TT/frameworks/native/libs/binder
SEC=$TT/hardware/interfaces/security
HW=$SEC/see/hwcrypto/default
GEN=$OUT/gen
NAME=android.hardware.trusty.hwcryptohal-service

for f in $CLANG_DIR/bin/clang++ $AIDL $SYSROOT/usr/include/stdio.h $CLANG_DIR/include/c++/v1/__config \
         $VENLIBS/libbinder.so $VENLIBS/libc++.so $SYSLIBS/libbinder_ndk.so $HW/hwcrypto_delegator.cpp \
         $BINDER/RpcTransportTipcAndroid.cpp; do
  [ -e $f ] || { echo "missing $f (scripts/keymint_hal_fetch.sh, scripts/trusty_fetch.sh)" >&2; exit 1; }
done
rm -rf $OUT
mkdir -p $GEN/aidl/ndk $GEN/aidl/cpp $GEN/aidl/include $GEN/obj $GEN/devlibs

# 1. AIDL, ndk and cpp backends: aidl_both <api dir of the frozen version> <version>
aidl_both() {
  local api=$1 ver=$2 hash lang
  hash=$(tail -1 $api/.hash)
  for lang in ndk cpp; do
    find $api -name '*.aidl' | sort | while read -r f; do
      $AIDL --lang=$lang --structured --stability vintf --min_sdk_version $API --version $ver \
        --hash "$hash" -I $api -h $GEN/aidl/include -o $GEN/aidl/$lang $f
    done
  done
}
aidl_both $SEC/see/hwcrypto/aidl/aidl_api/android.hardware.security.see.hwcrypto/1 1
aidl_both $SEC/sharedsecret/aidl/aidl_api/android.hardware.security.sharedsecret/1 1
echo "aidl: $(find $GEN/aidl/ndk $GEN/aidl/cpp -name '*.cpp' | wc -l) sources"   # the two backends write the same file names

# 2. compile: Soong's global flags (as scripts/gatekeeper_storage_build.sh), the platform libc++
INC="-I $GEN/aidl/include -I $BINDER/include -I $BINDER/include_trusty -I $BINDER
  -I $BINDER/ndk/include_cpp -I $BINDER/ndk/include_ndk -I $BINDER/ndk/include_platform
  -I $TT/system/core/libutils/include -I $TT/system/core/libutils/binder/include
  -I $TT/system/core/libcutils/include -I $TT/system/libbase/include
  -I $A17/system/logging/liblog/include -I $TT/system/core/trusty/libtrusty/include -I $HW
  -I $TT/external/fmtlib/include"
COMMON="--target=$TARGET$API --sysroot=$SYSROOT -O2 -g0 -fPIE -DANDROID -DNDEBUG -UDEBUG
  -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__
  -D_FORTIFY_SOURCE=3 -D_FILE_OFFSET_BITS=64 -fno-exceptions -fno-strict-aliasing -funwind-tables
  -ffunction-sections -fdata-sections -fno-short-enums -ffp-contract=off
  -Wall -Wextra -Werror -Wno-error=deprecated-declarations -Wno-c23-extensions
  -Wno-c99-designator -Wno-gnu-folding-constant -Wno-inconsistent-missing-override
  -Wno-reorder-init-list -Wno-sign-compare -Wno-unused -Wno-missing-field-initializers
  -Wno-implicit-int-float-conversion -Wno-deprecated-copy -Wno-zero-as-null-pointer-constant
  -Wno-deprecated-anon-enum-enum-conversion -Wno-deprecated-enum-enum-conversion
  -Wno-non-c-typedef-for-linkage -Wno-unterminated-string-initialization
  -Wno-character-conversion -Wno-vla-cxx-extension -Wno-cast-function-type-mismatch
  -Wno-gnu-include-next -Wno-unused-parameter"
CC="$CLANG_DIR/bin/clang $COMMON -std=gnu23"
# -fno-rtti as Soong builds C++ (the device's libbinder has no type information to refer to)
CXX="$CLANG_DIR/bin/clang++ $COMMON -std=gnu++23 -fno-rtti -nostdinc++ -isystem $CLANG_DIR/include/c++/v1"
pids=()
for s in $(find $GEN/aidl/ndk $GEN/aidl/cpp -name '*.cpp' | sort) $HW/hwcrypto_delegator.cpp $HW/hwcryptolib.cpp \
         $HW/hwcryptosharedsecretlib.cpp $HW/delegatorhelpers.cpp \
         $BINDER/RpcTransportTipcAndroid.cpp $BINDER/RpcTrusty.cpp \
         $TT/system/core/trusty/libtrusty/trusty.c; do
  o=$GEN/obj/$(echo ${s#$ROOT/} | tr / _).o
  case $s in
    *.c) $CC $INC -c $s -o $o & ;;
    *)   $CXX $INC -c $s -o $o & ;;
  esac
  pids+=($!)
done
fail=0
for p in "${pids[@]}"; do wait $p || fail=1; done
[ $fail = 0 ] || { echo "compile failed" >&2; exit 1; }

# 3. link against the device's libraries
cp $VENLIBS/libbinder.so $VENLIBS/libutils.so $VENLIBS/libbase.so $VENLIBS/libcutils.so \
   $VENLIBS/libc++.so $SYSLIBS/libbinder_ndk.so $SYSLIBS/liblog.so $GEN/devlibs/
$CLANG_DIR/bin/clang++ --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -pie \
  -Wl,--gc-sections -Wl,--as-needed -nostdlib++ -o $GEN/$NAME $GEN/obj/*.o \
  -L$GEN/devlibs -lbinder_ndk -lbinder -lutils -lbase -lcutils -llog -lc++ -ldl
$CLANG_DIR/bin/llvm-strip -o $OUT/$NAME $GEN/$NAME
echo "$NAME: $(stat -c %s $OUT/$NAME) bytes, needs: $($CLANG_DIR/bin/llvm-readelf -d $OUT/$NAME | awk '/NEEDED/ {gsub(/[][]/, "", $5); printf "%s ", $5}')"
