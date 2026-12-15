#!/bin/bash
# Build the Android 17 Gatekeeper HAL for Trusty and storageproxyd without an Android build.
#
#   android.hardware.gatekeeper-service.trusty   system/core/trusty/gatekeeper
#   storageproxyd                                system/core/trusty/storage/proxy
#
# Both are built the way their Android.bp builds them (sources, flags; vendor variant), with the
# compilers of the Trusty tree against the NDK r29 sysroot. The libraries they use are compiled
# from the same release and linked in statically: libbase, libcutils (properties, trace),
# libgatekeeper, libtrusty, libfstab, the wakelock part of libhardware_legacy, the NDK backend
# of the AIDL interfaces (gatekeeper V1 with keymint V6 and secureclock V1, vold V1, suspend V1)
# and libc++. What is left to the device: libbinder_ndk, liblog, libc, libm, libdl. The
# programs of the Trusty prebuilt used before (Android 16) needed six libraries in /odm/lib64.
#
# Usage: scripts/gatekeeper_storage_build.sh
#   -> build/gatekeeper-storage/android.hardware.gatekeeper-service.trusty, storageproxyd
# Inputs: scripts/keymint_hal_fetch.sh (src/a17, src/ndk), scripts/trusty_fetch.sh (compilers
# and the projects the Trusty tree has: system/core, libbase, gatekeeper, libhardware, ...),
# scripts/aidl_build.sh (the aidl compiler of the release).
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
A17=$ROOT/src/a17
OUT=${GKSP_OUT:-$ROOT/build/gatekeeper-storage}
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
AIDL=$ROOT/build/aidl/aidl
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
API=35
TARGET=aarch64-linux-android
NDKLIB=$SYSROOT/usr/lib/$TARGET
DEVLIBS=$A17/device-libs/SYSTEM/lib64
CORE=$TT/system/core
LIBBASE=$TT/system/libbase
CUTILS=$CORE/libcutils
HWI=$TT/hardware/interfaces
SHWI=$A17/system/hardware/interfaces
BINDER=$A17/frameworks/native/libs/binder
LEGACY=$A17/hardware/libhardware_legacy
FSTAB=$A17/system/fs/fs_mgr/libfstab
GEN=$OUT/gen
for f in $CLANG_DIR/bin/clang $AIDL $SYSROOT/usr/include/c++/v1/vector $NDKLIB/libc++_static.a \
         $DEVLIBS/libbinder_ndk.so $CORE/trusty/gatekeeper/service.cpp $LIBBASE/logging.cpp \
         $FSTAB/fstab.cpp $LEGACY/power.cpp $SHWI/vold/aidl_api/android.system.vold/1/.hash; do
  [ -e $f ] || { echo "missing $f (scripts/keymint_hal_fetch.sh, scripts/trusty_fetch.sh, scripts/aidl_build.sh)" >&2; exit 1; }
done
rm -rf $GEN
mkdir -p $GEN/aidl/src $GEN/aidl/include $GEN/obj $GEN/devlibs

# 1. AIDL, NDK backend. aidl_ndk <root> <version> <hash> <import roots>...: every .aidl under root
aidl_ndk() {
  local root=$1 ver=$2 hash=$3; shift 3
  local imports="-I $root" i
  for i in "$@"; do imports="$imports -I $i"; done
  find $root -name '*.aidl' | sort | while read -r f; do
    $AIDL --lang=ndk --structured --stability vintf --min_sdk_version $API --version $ver \
      --hash "$hash" $imports -o $GEN/aidl/src -h $GEN/aidl/include $f
  done
}
frozen() { echo "$1 $2 $(tail -1 $1/.hash)"; }   # <aidl_api dir of a version> <version>
SC=$HWI/security/secureclock/aidl/aidl_api/android.hardware.security.secureclock/1
KM=$HWI/security/keymint/aidl                          # keymint V6, not frozen in the release
aidl_ndk $(frozen $SC 1)
( cd $KM && find android -name '*.aidl' ) > /dev/null
# keymint "current": only the directory of its sources, not aidl_api
mkdir -p $GEN/aidl/keymint-src && cp -r $KM/android $GEN/aidl/keymint-src/
aidl_ndk $GEN/aidl/keymint-src 6 notfrozen $SC
aidl_ndk $(frozen $HWI/gatekeeper/aidl/aidl_api/android.hardware.gatekeeper/1 1) $GEN/aidl/keymint-src $SC
aidl_ndk $(frozen $SHWI/vold/aidl_api/android.system.vold/1 1)
aidl_ndk $(frozen $SHWI/suspend/aidl/aidl_api/android.system.suspend/1 1)
echo "aidl: $(find $GEN/aidl/src -name '*.cpp' | wc -l) sources"

# 2. compile. Vendor variant (__ANDROID_VENDOR__: binder objects get vendor stability)
INC="-I $GEN/aidl/include -I $BINDER/ndk/include_cpp -I $BINDER/ndk/include_ndk
  -I $BINDER/ndk/include_platform -I $A17/system/logging/liblog/include -I $LIBBASE/include
  -I $TT/external/fmtlib/include -I $CUTILS/include -I $CORE/libutils/include
  -I $CORE/libsystem/include -I $TT/hardware/libhardware/include -I $TT/system/gatekeeper/include
  -I $CORE/trusty/libtrusty/include -I $TT/trusty/user/base/interface/storage/include
  -I $FSTAB/include -I $A17/system/gsid/include -I $LEGACY/include"
# the global flags of Soong in the release (build/soong/cc/config/global.go): language versions,
# defines, code generation and the warnings it turns off; then -Werror as the Android.bp files have
COMMON="--target=$TARGET$API --sysroot=$SYSROOT -O2 -g0 -fPIE -DANDROID -DNDEBUG -UDEBUG
  -D__ANDROID_UNAVAILABLE_SYMBOLS_ARE_WEAK__ -D__ANDROID_VENDOR__ -D__ANDROID_VNDK__
  -D_FORTIFY_SOURCE=3 -D_FILE_OFFSET_BITS=64 -fno-exceptions -fno-strict-aliasing -funwind-tables
  -ffunction-sections -fdata-sections -fno-short-enums -ffp-contract=off
  -Wall -Wextra -Wpointer-arith -Werror -Wno-error=deprecated-declarations -Wno-c23-extensions
  -Wno-c99-designator -Wno-gnu-folding-constant -Wno-inconsistent-missing-override
  -Wno-reorder-init-list -Wno-sign-compare -Wno-unused -Wno-missing-field-initializers
  -Wno-packed-non-pod -Wno-implicit-int-float-conversion -Wno-tautological-overlap-compare
  -Wno-deprecated-copy -Wno-zero-as-null-pointer-constant -Wno-deprecated-anon-enum-enum-conversion
  -Wno-deprecated-enum-enum-conversion -Wno-non-c-typedef-for-linkage -Wno-align-mismatch
  -Wno-invalid-specialization -Wno-unterminated-string-initialization -Wno-implicit-enum-enum-cast
  -Wno-character-conversion -Wno-incompatible-pointer-types -Wno-c2y-extensions
  -Wno-vla-cxx-extension -Wno-cast-function-type-mismatch -Wno-gnu-include-next"
CC="$CLANG_DIR/bin/clang $COMMON -std=gnu23"
CXX="$CLANG_DIR/bin/clang++ $COMMON -std=gnu++23"
pids=()
cc() {   # <archive name> <extra flags> <sources>...
  local lib=$1 flags=$2 s o; shift 2
  mkdir -p $GEN/obj/$lib
  for s in "$@"; do
    o=$GEN/obj/$lib/$(basename ${s%.*}).o
    case $s in
      *.c) $CC $flags $INC -c $s -o $o & ;;
      *)   $CXX $flags $INC -c $s -o $o & ;;
    esac
    pids+=($!)
  done
}
cc aidl "" $(find $GEN/aidl/src -name '*.cpp' | sort)
cc base "-Wexit-time-destructors" $(for s in chrono_utils cmsg file hex logging mapped_file parsebool \
  parsenetaddress posix_strerror_r process properties result stringprintf strings threads \
  errors_unix; do echo $LIBBASE/$s.cpp; done)
cc cutils "" $CUTILS/properties.cpp $CUTILS/trace-dev.cpp
cc gatekeeper "" $TT/system/gatekeeper/gatekeeper_messages.cpp $TT/system/gatekeeper/gatekeeper.cpp
cc trusty "" $CORE/trusty/libtrusty/trusty.c
cc fstab "-DNO_SKIP_MOUNT" $FSTAB/fstab.cpp $FSTAB/boot_config.cpp $FSTAB/slotselect.cpp
cc power "-DQEMU_HARDWARE -Wexit-time-destructors -fno-c++-static-destructors" $LEGACY/power.cpp
cc gk_hal "-fvisibility=hidden" $CORE/trusty/gatekeeper/service.cpp \
  $CORE/trusty/gatekeeper/trusty_gatekeeper_ipc.c $CORE/trusty/gatekeeper/trusty_gatekeeper.cpp
cc storageproxyd "-DSTORAGEPROXYD_RPMB_MMC_SUPPORT=1 -DSTORAGEPROXYD_RPMB_UFS_SUPPORT=1 -DVENDOR_FS_READY_PROPERTY" \
  $(for s in checkpoint_handling.cpp ipc.c rpmb.c storage.c proxy.c watchdog.cpp; do echo $CORE/trusty/storage/proxy/$s; done)
fail=0
for p in "${pids[@]}"; do wait $p || fail=1; done
[ $fail = 0 ] || { echo "compile failed" >&2; exit 1; }
for lib in aidl base cutils gatekeeper trusty fstab power; do
  $CLANG_DIR/bin/llvm-ar rcs $GEN/lib$lib.a $GEN/obj/$lib/*.o
done

# 3. link: libc++ of the NDK statically; libbinder_ndk of the device (the NDK's lacks the
#    platform functions), liblog and libc from the NDK sysroot
cp $DEVLIBS/libbinder_ndk.so $GEN/devlibs/
UNWIND=$(dirname "$(find $CLANG_DIR/lib/clang -path '*/aarch64/libunwind.a' | head -1)")
link() {   # <program> <objects and archives>...
  local prog=$1; shift
  $CLANG_DIR/bin/clang++ --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -pie \
    -Wl,--gc-sections -Wl,--as-needed -nostdlib++ -o $GEN/$prog "$@" \
    $NDKLIB/libc++_static.a $NDKLIB/libc++abi.a -L$UNWIND -l:libunwind.a \
    -L$GEN/devlibs -lbinder_ndk -llog -ldl
  $CLANG_DIR/bin/llvm-strip -o $OUT/$prog $GEN/$prog
  echo "$prog: $(stat -c %s $OUT/$prog) bytes, needs: $($CLANG_DIR/bin/llvm-readelf -d $OUT/$prog | awk '/NEEDED/ {gsub(/[][]/, "", $5); printf "%s ", $5}')"
}
link android.hardware.gatekeeper-service.trusty $GEN/obj/gk_hal/*.o \
  $GEN/libgatekeeper.a $GEN/libtrusty.a $GEN/libaidl.a $GEN/libbase.a $GEN/libcutils.a
link storageproxyd $GEN/obj/storageproxyd/*.o \
  $GEN/libfstab.a $GEN/libtrusty.a $GEN/libpower.a $GEN/libaidl.a $GEN/libbase.a $GEN/libcutils.a
