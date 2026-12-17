#!/bin/bash
# The Android side of the security VM, built from the Android 17 release without an Android
# build (the system_ext programs of packages/modules/Virtualization/guest/trusty/security_vm and
# system/core/trusty/keymint):
#
#   trusty_security_vm_launcher                          starts the security VM through the
#       early Virtualization service (early_vms.xml) and registers the VM's RPC services as
#       IAccessor binders, which KeyMint, Gatekeeper and their clients reach through
#       servicemanager
#   android.hardware.security.keymint-service.trusty_system_vm
#       the system_ext KeyMint HAL: passes the platform values (patch levels, root of trust from
#       the boot properties) to the VM's KeyMint and provisions it; with the TEE trusted HALs it
#       serves no HAL itself (--skip-hal for all four, see its init file)
#
# Steps (as scripts/keymint_hal_build.sh, which builds the vendor KeyMint HAL for the TEE):
#   1. AIDL Rust sources: the frozen KeyMint interfaces, and the unstable interfaces of the
#      Virtualization service and of the Trusty VM services (commservice, provisioning)
#   2. binder for Rust (system variant) and RPC binder: bindgen of the binder headers, the
#      compat shims
#   3. a cargo workspace (android/security-vm/gen_workspace.py) over the Trusty tree and its
#      crate collection, built for aarch64-linux-android with the Rust toolchain of the tree and
#      linked against the device's libbinder_ndk.so and libbinder_rpc_unstable.so
#
# Usage: scripts/security_vm_android_build.sh
#   -> build/security-vm-android/{trusty_security_vm_launcher,
#      android.hardware.security.keymint-service.trusty_system_vm,
#      keymint_provisioning_tool (attestation IDs and keys for the VM's KeyMint,
#      system/core/trusty/keymint/provisioning; scripts/attestation_provision.sh runs it)}
#        scripts/security_vm_android_build.sh vts
#   -> the VTS parts in Rust of the same workspace (scripts/vts_build.sh calls it):
#      build/security-vm-android/vts/VtsAidlSecureClockTargetTest
#      build/security-vm-android/vts/hwtrust/   the Rust part of libhwtrust_cxx (the DICE chain
#          and CSR checks of the KeyMint and RKP VTS): libhwtrust_cxx_bridge.a, the C++ code that
#          cxxbridge generates for it (lib.rs.cpp, include/hwtrust/lib.rs.h, include/rust/cxx.h)
#          and the wrappers of BoringSSL's inline functions for bssl-sys (bssl_sys_staticfns.c)
# Inputs: scripts/trusty_fetch.sh, scripts/keymint_hal_fetch.sh (device libraries, NDK sysroot,
#         build-script crates), scripts/aidl_build.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
A17=$ROOT/src/a17
OUT=${SVMA_OUT:-$ROOT/build/security-vm-android}
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
RUST_DIR=$TT/prebuilts/rust-toolchain/linux-x86/1.96.0
AIDL=$ROOT/build/aidl/aidl
BINDGEN=$TT/prebuilts/clang-tools/linux-x86/bin/bindgen
GLUE=$TT/system/tools/aidl/build/aidl_rust_glue.py
SYSROOT=$ROOT/src/ndk/android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot
API=35
TARGET=aarch64-linux-android
DEVLIBS=$A17/device-libs/SYSTEM/lib64
NDKLIB=$SYSROOT/usr/lib/$TARGET
BINDER=$TT/frameworks/native/libs/binder
IFACES=$TT/hardware/interfaces/security
VIRT=$TT/packages/modules/Virtualization
GEN=$OUT/gen
KMNAME=android.hardware.security.keymint-service.trusty_system_vm

for f in $CLANG_DIR/bin/clang $RUST_DIR/bin/cargo $AIDL $BINDGEN $GLUE $SYSROOT/usr/include/stdio.h \
         $DEVLIBS/libbinder_ndk.so $DEVLIBS/libbinder_rpc_unstable.so \
         $BINDER/include_rpc_unstable/binder_rpc_unstable.hpp \
         $VIRT/guest/trusty/security_vm/launcher/src/main.rs $TT/system/core/trusty/keymint/src/keymint_hal_system_vm_main.rs; do
  [ -e $f ] || { echo "missing $f" >&2; exit 1; }
done
rm -rf $GEN
mkdir -p $GEN/aidl

# 1. AIDL
# frozen interface: aidl_frozen <dir> <package> <version> <import package/version>...
aidl_frozen() {
  local dir=$1 pkg=$2 ver=$3; shift 3
  local api=$IFACES/$dir/aidl/aidl_api/$pkg/$ver imports="-I $IFACES/$dir/aidl/aidl_api/$pkg/$ver" crates=""
  for imp in "$@"; do
    local ipkg=${imp%/*} iver=${imp#*/} idir
    idir=$(echo "$ipkg" | sed 's/^android\.hardware\.security\.//')
    imports="$imports -I $IFACES/$idir/aidl/aidl_api/$ipkg/$iver"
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
# unstable interface: aidl_unstable <crate dir> <include root> <source dir> <import crate>...
aidl_unstable() {
  local dir=$1 inc=$2 src=$3; shift 3
  local out=$GEN/aidl/$dir/src crates=""
  for c in "$@"; do crates="$crates -I $c"; done
  mkdir -p $out
  find $src -name '*.aidl' | sort | while read -r f; do
    $AIDL --lang=rust -I $inc -o $out $f
  done
  python3 -I $GLUE $GEN/aidl/$dir/lib.rs $out $(find $out -name '*.rs' | sort) $crates
}
aidl_frozen secureclock android.hardware.security.secureclock 1
aidl_frozen sharedsecret android.hardware.security.sharedsecret 1
aidl_frozen rkp android.hardware.security.rkp 3
aidl_frozen keymint android.hardware.security.keymint 5 android.hardware.security.secureclock/1
TIF=$TT/trusty/user/base/interface
aidl_unstable commservice $TIF/commservice/aidl $TIF/commservice/aidl/android/trusty/commservice
aidl_unstable provisioning $TIF/provisioning/aidl $TIF/provisioning/aidl/android/trusty/provisioning
VAIDL=$VIRT/android/virtualizationservice/aidl
aidl_unstable virtualizationcommon $VAIDL $VAIDL/android/system/virtualizationcommon
aidl_unstable virtualizationservice $VAIDL $VAIDL/android/system/virtualizationservice \
  android_system_virtualizationcommon
echo "aidl: $(find $GEN/aidl -name '*.rs' | wc -l) files"

# 2. binder (system variant: no __ANDROID_VENDOR__) and RPC binder
CFLAGS="--target=$TARGET$API --sysroot=$SYSROOT -I $BINDER/ndk/include_cpp \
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
# rpcbinder/Android.bp: libbinder_rpc_unstable_bindgen
$BINDGEN $BINDER/rust/rpcbinder/BinderBindings.hpp -o $GEN/binder_rpc_unstable_bindgen.rs \
  --blocklist-type AIBinder --raw-line 'use binder_ndk_sys::AIBinder;' \
  --rustified-enum ARpcSession_FileDescriptorTransportMode \
  -- -x c++ -std=c++17 -I $BINDER/include_rpc_unstable $CFLAGS
sed -i '1i #![allow(non_camel_case_types, non_snake_case, non_upper_case_globals, dead_code)]' \
  $GEN/binder_rpc_unstable_bindgen.rs
if [ "${1:-}" = vts ]; then
  # boringssl/Android.bp: libbssl_sys_raw (bindgen with handle_static_inline)
  BSSL=$TT/external/boringssl/src
  $BINDGEN $BSSL/rust/bssl-sys/wrapper.h -o $GEN/bssl_sys_bindgen.rs --no-derive-default \
    --enable-function-attribute-detection --use-core --default-macro-constant-type=signed \
    --rustified-enum=point_conversion_form_t \
    --allowlist-file='.*[[:punct:]]include[[:punct:]]openssl[[:punct:]].*\.h' \
    --allowlist-file='.*[[:punct:]]rust_wrapper\.h' \
    --experimental --wrap-static-fns --wrap-static-fns-path $GEN/bssl_sys_staticfns \
    -- --target=$TARGET$API --sysroot=$SYSROOT -I $BSSL/include -I $BSSL/rust/bssl-sys
fi
$CLANG_DIR/bin/clang++ $CFLAGS -std=c++20 -O2 -fPIC -c $BINDER/rust/src/cpp/binder_rust.cpp \
  -o $GEN/binder_rust.o
$CLANG_DIR/bin/llvm-ar rcs $GEN/libbinder_rs_compat.a $GEN/binder_rust.o

# 3. cargo
mkdir -p $GEN/devlibs
cp $DEVLIBS/libbinder_ndk.so $DEVLIBS/libbinder_rpc_unstable.so $GEN/devlibs/
python3 -I $ROOT/android/security-vm/gen_workspace.py $ROOT $OUT
RTLIB=$(dirname "$(find $CLANG_DIR/lib/clang -path '*linux*' -name "libclang_rt.builtins-aarch64-android.a" | head -1)")
UNWIND=$(dirname "$(find $CLANG_DIR/lib/clang -path '*/aarch64/libunwind.a' | head -1)")
cat > $OUT/link.sh <<EOF
#!/bin/sh
exec $CLANG_DIR/bin/clang --target=$TARGET$API --sysroot=$SYSROOT -fuse-ld=lld -L$GEN/devlibs -L$UNWIND "\$@" $RTLIB/libclang_rt.builtins-aarch64-android.a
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
rustflags = ["-Zbranch-protection=bti", "-Clinker-flavor=gcc"]
EOF
export PATH=$RUST_DIR/bin:$PATH
export KMHAL_GEN=$GEN KMHAL_DEVICE_LIBS=$GEN/devlibs KMHAL_NDK_LIB=$NDKLIB
export CARGO_HOME=$OUT/cargo-home
export RUSTC_BOOTSTRAP=1   # -Z flags on the release toolchain, as Soong does
cd $OUT/ws
if [ "${1:-}" = vts ]; then
  cargo build --offline --release -p vts_secureclock -p hwtrust_cxx_bridge
  mkdir -p $OUT/vts
  $CLANG_DIR/bin/llvm-strip -o $OUT/vts/VtsAidlSecureClockTargetTest $OUT/target/$TARGET/release/vts_secureclock
  echo "VtsAidlSecureClockTargetTest: $(stat -c %s $OUT/vts/VtsAidlSecureClockTargetTest) bytes"
  # libhwtrust_cxx (hwtrust/cxxbridge/Android.bp): the generator runs on the host
  HW=$OUT/vts/hwtrust BRIDGE=$A17/tools/security/remote_provisioning/hwtrust/cxxbridge/lib.rs
  rm -rf $HW
  mkdir -p $HW/include/hwtrust $HW/include/rust
  cargo build --offline --release --target x86_64-unknown-linux-gnu --bin cxxbridge
  CXXBRIDGE=$OUT/target/x86_64-unknown-linux-gnu/release/cxxbridge
  $CXXBRIDGE $BRIDGE --header > $HW/include/hwtrust/lib.rs.h
  $CXXBRIDGE $BRIDGE > $HW/lib.rs.cpp
  cp $A17/external/rust/cxx/include/cxx.h $HW/include/rust/cxx.h
  cp $OUT/target/$TARGET/release/libhwtrust_cxx_bridge.a $GEN/bssl_sys_staticfns.c $HW/
  echo "hwtrust: $(stat -c %s $HW/libhwtrust_cxx_bridge.a) bytes"
  exit 0
fi
cargo build --offline --release --bin trusty_security_vm_launcher --bin keymint_hal_system_vm \
  --bin keymint_provisioning_tool
$CLANG_DIR/bin/llvm-strip -o $OUT/trusty_security_vm_launcher $OUT/target/$TARGET/release/trusty_security_vm_launcher
$CLANG_DIR/bin/llvm-strip -o $OUT/$KMNAME $OUT/target/$TARGET/release/keymint_hal_system_vm
$CLANG_DIR/bin/llvm-strip -o $OUT/keymint_provisioning_tool $OUT/target/$TARGET/release/keymint_provisioning_tool
for p in trusty_security_vm_launcher $KMNAME keymint_provisioning_tool; do
  echo "$p: $(stat -c %s $OUT/$p) bytes, needs: $($CLANG_DIR/bin/llvm-readelf -d $OUT/$p | awk '/NEEDED/ {gsub(/[][]/, "", $5); printf "%s ", $5}')"
done
