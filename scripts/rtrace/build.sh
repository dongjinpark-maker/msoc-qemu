#!/bin/bash
# Build the round-trip trace tools (scripts/rtrace):
#   build/rtrace/rtrace.so    QEMU plugin, for the QEMU of build/qemu (scripts/qemu_build.sh)
#   build/rtrace/rtrace_app   the Android program that signs once through keystore2 and switches
#                             the recording on and off, against the device's libbinder_ndk.so
#   scripts/rtrace/build.sh app   only the program (a running QEMU has the plugin file mapped)
# Inputs: src/qemu (plugin header), scripts/aidl_build.sh (aidl), scripts/keymint_hal_fetch.sh
# (NDK sysroot, keystore2 AIDL, device libraries), scripts/trusty_fetch.sh (compilers, KeyMint
# and secureclock AIDL).
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../.." && pwd)
TT=$ROOT/src/trusty
A17=$ROOT/src/a17
OUT=$ROOT/build/rtrace
GEN=$OUT/gen
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
AIDL=$ROOT/build/aidl/aidl
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
API=35
TARGET=aarch64-linux-android
NDKLIB=$SYSROOT/usr/lib/$TARGET
DEVLIBS=$A17/device-libs/SYSTEM/lib64
BINDER=$A17/frameworks/native/libs/binder
HWI=$TT/hardware/interfaces
KS2=$A17/system/hardware/interfaces/keystore2/aidl/aidl_api/android.system.keystore2/5
KM=$HWI/security/keymint/aidl/aidl_api/android.hardware.security.keymint/5
SC=$HWI/security/secureclock/aidl/aidl_api/android.hardware.security.secureclock/1
for f in $ROOT/src/qemu/include/plugins/qemu-plugin.h $CLANG_DIR/bin/clang++ $AIDL $KS2/.hash \
         $KM/.hash $SC/.hash $DEVLIBS/libbinder_ndk.so $NDKLIB/libc++_static.a; do
  [ -e $f ] || { echo "missing $f" >&2; exit 1; }
done
rm -rf "${GEN:?}"
mkdir -p $GEN/aidl/src $GEN/aidl/include $GEN/obj

# QEMU plugin
[ "${1:-}" = app ] || gcc -O2 -g -Wall -Wextra -Wno-unused-parameter -shared -fPIC $(pkg-config --cflags glib-2.0) \
  -I $ROOT/src/qemu/include/plugins -o $OUT/rtrace.so $ROOT/scripts/rtrace/rtrace.c

# AIDL, NDK backend: keystore2 V5 and what it imports (keymint V5, secureclock V1)
aidl_ndk() {   # <aidl_api dir of a version> <version> <import dirs>...
  local root=$1 ver=$2 hash imports i; shift 2
  hash=$(tail -1 $root/.hash)
  imports="-I $root"; for i in "$@"; do imports="$imports -I $i"; done
  find $root -name '*.aidl' | sort | while read -r f; do
    $AIDL --lang=ndk --structured --stability vintf --min_sdk_version $API --version $ver \
      --hash "$hash" $imports -o $GEN/aidl/src -h $GEN/aidl/include $f
  done
}
aidl_ndk $SC 1
aidl_ndk $KM 5 $SC
aidl_ndk $KS2 5 $KM $SC

# the program: frame pointers everywhere, so the plugin's frame chains reach into it
CXX="$CLANG_DIR/bin/clang++ --target=$TARGET$API --sysroot=$SYSROOT -O2 -g -fPIE -std=gnu++20
  -fno-omit-frame-pointer -mno-omit-leaf-frame-pointer -DANDROID -I $GEN/aidl/include
  -I $BINDER/ndk/include_cpp -I $BINDER/ndk/include_ndk -I $BINDER/ndk/include_platform"
pids=()
for s in $(find $GEN/aidl/src -name '*.cpp') $ROOT/scripts/rtrace/rtrace_app.cpp; do
  $CXX -c $s -o $GEN/obj/$(echo ${s#$GEN/aidl/src/} | tr / _ | sed 's/\.cpp$/.o/') & pids+=($!)
done
fail=0; for p in "${pids[@]}"; do wait $p || fail=1; done
[ $fail = 0 ] || { echo "compile failed" >&2; exit 1; }
mkdir -p $GEN/devlibs && cp $DEVLIBS/libbinder_ndk.so $GEN/devlibs/
UNWIND=$(dirname "$(find $CLANG_DIR/lib/clang -path '*/aarch64/libunwind.a' | head -1)")
$CLANG_DIR/bin/clang++ --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -pie -nostdlib++ \
  -o $OUT/rtrace_app $GEN/obj/*.o $NDKLIB/libc++_static.a $NDKLIB/libc++abi.a \
  -L$UNWIND -l:libunwind.a -L$GEN/devlibs -lbinder_ndk -llog -ldl
ls -la $OUT/rtrace.so $OUT/rtrace_app | awk '{print $9": "$5" bytes"}'
