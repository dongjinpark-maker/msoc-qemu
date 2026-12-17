#!/bin/bash
# Build the Android 17 KeyMint HAL for Trusty without an Android build, and with it the
# Secretkeeper HAL for Trusty (system/core/trusty/secretkeeper, same workspace).
#
# The program is android.hardware.security.keymint-service.trusty_tee of the Android 17 release
# (system/core/trusty/keymint, without the feature "nonsecure": the root of trust comes from the
# bootloader, bootloader/app/exynos_main/boot/tee_session.c, not from Android properties; until
# 2026-12-17 it was the nonsecure variant). It speaks KeyMint interface V5, which has ML-DSA; the
# HAL of the Trusty prebuilt used before is V4.
#
#   1. AIDL: Rust sources of the frozen interfaces (keymint V5, rkp V3, secureclock V1,
#      sharedsecret V1) with the aidl compiler of the Trusty tree, wrapped into crates the way
#      Soong does it (system/tools/aidl/build/aidl_rust_glue.py)
#   2. binder for Rust: bindgen of the NDK binder headers (flags of Android.bp), the C++ compat
#      shims compiled into a static library
#   3. a cargo workspace (android/keymint-hal/gen_workspace.py) over the sources in src/a17 and
#      Android's crate collection, built for aarch64-linux-android with the Rust toolchain of
#      the Trusty tree, linked against the NDK sysroot and the device's libbinder_ndk.so
#
# Usage: scripts/keymint_hal_build.sh
#   -> build/keymint-hal/android.hardware.security.keymint-service.trusty_tee
#      build/keymint-hal/android.hardware.security.secretkeeper.trusty
#         (the Secretkeeper HAL: AIDL secretkeeper V2 / authgraph V1 and the AuthGraph and
#         Secretkeeper libraries come from the Trusty tree, src/trusty, which has the release)
# Inputs: scripts/keymint_hal_fetch.sh (src/a17, src/ndk), scripts/trusty_fetch.sh (toolchains).
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
A17=$ROOT/src/a17
OUT=${KMHAL_OUT:-$ROOT/build/keymint-hal}
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
RUST_DIR=$TT/prebuilts/rust-toolchain/linux-x86/1.96.0
AIDL=$ROOT/build/aidl/aidl     # scripts/aidl_build.sh: the aidl of the release
BINDGEN=$TT/prebuilts/clang-tools/linux-x86/bin/bindgen
GLUE=$TT/system/tools/aidl/build/aidl_rust_glue.py
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
API=35
TARGET=aarch64-linux-android
DEVLIBS=$A17/device-libs/SYSTEM/lib64
NDKLIB=$SYSROOT/usr/lib/$TARGET
BINDER=$A17/frameworks/native/libs/binder
IFACES=$A17/hardware/interfaces/security
GEN=$OUT/gen
NAME=android.hardware.security.keymint-service.trusty_tee
SKNAME=android.hardware.security.secretkeeper.trusty
for f in $CLANG_DIR/bin/clang $RUST_DIR/bin/cargo $AIDL $BINDGEN $GLUE $SYSROOT/usr/include/stdio.h \
         $DEVLIBS/libbinder_ndk.so $A17/system/core/trusty/keymint/src/keymint_hal_main.rs; do
  [ -e $f ] || { echo "missing $f (scripts/keymint_hal_fetch.sh, scripts/trusty_fetch.sh)" >&2; exit 1; }
done
rm -rf $GEN
mkdir -p $GEN/aidl

# 1. AIDL. aidl_crate <dir> <package> <version> <import package/version>...
aidl_crate() {
  local dir=$1 pkg=$2 ver=$3; shift 3
  local ifaces=${AIDL_IFACES:-$IFACES}
  local api=$ifaces/$dir/aidl/aidl_api/$pkg/$ver imports="-I $ifaces/$dir/aidl/aidl_api/$pkg/$ver" crates=""
  for imp in "$@"; do
    local ipkg=${imp%/*} iver=${imp#*/} idir
    idir=$(echo "$ipkg" | sed 's/^android\.hardware\.security\.//')
    imports="$imports -I $ifaces/$idir/aidl/aidl_api/$ipkg/$iver"
    crates="$crates -I $(echo "$ipkg" | tr . _)"
  done
  local out=$GEN/aidl/$dir/src
  mkdir -p $out
  find $api -name '*.aidl' | sort | while read -r f; do
    $AIDL --lang=rust --structured --version $ver --hash "$(tail -1 $api/.hash)" --stability vintf \
      --min_sdk_version $API -o $out $imports $f
  done
  python3 -I $GLUE $GEN/aidl/$dir/lib.rs $out $(find $out -name '*.rs' | sort) $crates
}
aidl_crate secureclock android.hardware.security.secureclock 1
aidl_crate sharedsecret android.hardware.security.sharedsecret 1
aidl_crate rkp android.hardware.security.rkp 3
aidl_crate keymint android.hardware.security.keymint 5 android.hardware.security.secureclock/1
AIDL_IFACES=$TT/hardware/interfaces/security aidl_crate authgraph android.hardware.security.authgraph 1
AIDL_IFACES=$TT/hardware/interfaces/security aidl_crate secretkeeper android.hardware.security.secretkeeper 2 \
  android.hardware.security.authgraph/1
echo "aidl: $(find $GEN/aidl -name '*.rs' | wc -l) files"

# 2. binder: bindings and the compat shims
CFLAGS="--target=$TARGET$API --sysroot=$SYSROOT -D__ANDROID_VENDOR__ -I $BINDER/ndk/include_cpp \
  -I $BINDER/ndk/include_ndk -I $BINDER/ndk/include_platform"
export LIBCLANG_PATH=$CLANG_DIR/lib CLANG_PATH=$CLANG_DIR/bin/clang
FLAGS=$(sed 's/"//g' $BINDER/rust/libbinder_ndk_bindgen_flags.txt | tr '\n' ' ')
$BINDGEN $BINDER/rust/sys/BinderBindings.hpp -o $GEN/binder_ndk_bindings.rs $FLAGS \
  --blocklist-type sockaddr --raw-line 'use libc::sockaddr;' \
  --blocklist-item AIBinder_Class_setTransactionCodeToFunctionNameMap \
  --blocklist-item AIBinder_Class_getFunctionName --use-core --ctypes-prefix ::core::ffi \
  -- -x c++ -std=c++17 -DANDROID_PLATFORM $CFLAGS
$BINDGEN $BINDER/rust/src/cpp/include/binder_rust.hpp -o $GEN/binder_ndk_compat_bindgen.rs \
  --raw-line '#![no_std]' --blocklist-type AIBinder_Class --blocklist-type AIBinder \
  --allowlist-function Compat_AIBinder_Class_setTransactionCodeToFunctionNameMap \
  --allowlist-function Compat_AIBinder_Class_getFunctionName \
  --allowlist-function Compat_AIBinder_requiresVintfDeclaration \
  --allowlist-function Compat_AIBinder_isVendorStable --allowlist-function Compat_AIBinder_isSystemStable \
  --raw-line 'use binder_ndk_sys::AIBinder_Class;' --raw-line 'use binder_ndk_sys::AIBinder;' \
  --use-core --ctypes-prefix ::core::ffi -- -x c++ -std=c++17 $CFLAGS
$CLANG_DIR/bin/clang++ $CFLAGS -std=c++20 -O2 -fPIC -c $BINDER/rust/src/cpp/binder_rust.cpp \
  -o $GEN/binder_rust.o
$CLANG_DIR/bin/llvm-ar rcs $GEN/libbinder_rs_compat.a $GEN/binder_rust.o

# 3. cargo
# only libbinder_ndk.so of the device on the link path; the rest comes from the NDK sysroot
mkdir -p $GEN/devlibs
cp $DEVLIBS/libbinder_ndk.so $GEN/devlibs/
DEVLIBS=$GEN/devlibs
python3 -I $ROOT/android/keymint-hal/gen_workspace.py $ROOT $OUT
RTLIB=$(dirname "$(find $CLANG_DIR/lib/clang -path '*linux*' -name "libclang_rt.builtins-aarch64-android.a" | head -1)")
UNWIND=$(dirname "$(find $CLANG_DIR/lib/clang -path '*/aarch64/libunwind.a' | head -1)")
cat > $OUT/link.sh <<EOF
#!/bin/sh
exec $CLANG_DIR/bin/clang --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -L$DEVLIBS -L$UNWIND "\$@" $RTLIB/libclang_rt.builtins-aarch64-android.a
EOF
chmod +x $OUT/link.sh
mkdir -p $OUT/ws/.cargo
cat > $OUT/ws/.cargo/config.toml <<EOF
[source.crates-io]
replace-with = "vendored"
[source.vendored]
directory = "$OUT/vendor"
[build]
target = "$TARGET"
target-dir = "$OUT/target"
[target.$TARGET]
linker = "$OUT/link.sh"
# Android's std for this target is built with BTI; every crate has to match it
rustflags = ["--cfg", "android_vendor", "-Zbranch-protection=bti", "-Clinker-flavor=gcc"]
EOF
export PATH=$RUST_DIR/bin:$PATH
export KMHAL_GEN=$GEN KMHAL_DEVICE_LIBS=$DEVLIBS KMHAL_NDK_LIB=$NDKLIB
export CARGO_HOME=$OUT/cargo-home
export RUSTC_BOOTSTRAP=1   # -Z flags on the release toolchain, as Soong does
cd $OUT/ws
cargo build --offline --release --bin keymint_hal_trusty --bin secretkeeper_hal_trusty
$CLANG_DIR/bin/llvm-strip -o $OUT/$NAME $OUT/target/$TARGET/release/keymint_hal_trusty
$CLANG_DIR/bin/llvm-strip -o $OUT/$SKNAME $OUT/target/$TARGET/release/secretkeeper_hal_trusty
for p in $NAME $SKNAME; do
  echo "$p: $(stat -c %s $OUT/$p) bytes, needs: $($CLANG_DIR/bin/llvm-readelf -d $OUT/$p | awk '/NEEDED/ {gsub(/[][]/, "", $5); printf "%s ", $5}')"
done
