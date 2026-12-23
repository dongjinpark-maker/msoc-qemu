#!/bin/bash
# Fetch what scripts/keymint_hal_build.sh needs to build the Android 17 KeyMint HAL for Trusty
# without an Android build, and what scripts/gatekeeper_storage_build.sh needs besides the
# Trusty tree (the Gatekeeper HAL and storageproxyd). Everything goes to src/ (not in git).
#
#   src/a17/<path>      Android 17 release sources (tag android-17.0.0_r2), shallow and sparse:
#                       the HAL (system/core/trusty/keymint), the Trusty IPC crate
#                       (system/core/trusty/libtrusty-rs), the KeyMint HAL library
#                       (system/keymint), the interfaces (hardware/interfaces/security/*/aidl),
#                       binder for Rust (frameworks/native/libs/binder) and the third-party
#                       crates Android ships (external/rust/android-crates-io, only those used)
#   src/a17/system/logging, system/core/libcutils/include: liblog for the host build of the
#                       aidl compiler (scripts/aidl_build.sh)
#   src/a17/system/fs/fs_mgr, system/gsid, hardware/libhardware_legacy,
#   src/a17/system/hardware/interfaces: libfstab, the GSI header, the wakelock library and the
#                       vold and suspend interfaces for storageproxyd
#   src/a17/external/selinux: libsepol and secilc, the policy compiler (scripts/secilc_build.sh)
#   src/a17/system/libvintf, system/tools/hidl: the VINTF test helper of the VTS tests
#                       (scripts/vts_build.sh) and the headers it needs; external/jsoncpp,
#                       external/avb, platform_testing, tools/security, external/rust/cxx: the
#                       other parts of the KeyMint, RKP and Rust VTS tests
#   src/a17/system/hardware/interfaces/keystore2/aidl: keystore2's AIDL, for the round-trip
#                       trace program (scripts/rtrace)
#   src/a17/external/libxml2 (headers) and the device's libxml2.so: the attestation key
#                       provisioning tool of the TEE's KeyMint (scripts/attestation_tools_build.sh)
#   src/a17/crates.io   crates that Android does not ship because Soong does not need them
#                       (build-script helpers), from crates.io, checked by SHA-256
#   src/a17/device-libs libbinder_ndk.so, liblog.so and libbinder_rpc_unstable.so of the device
#                       build (17174557), and the vendor libbinder.so, libutils.so, libc++.so,
#                       libbase.so, libcutils.so (for the C++ hwcrypto HAL), to link
#                       against: the NDK's libbinder_ndk.so lacks the platform functions a HAL
#                       uses (service manager, thread pool, VINTF stability)
#   src/ndk/            the aarch64 sysroot of NDK r29 (headers, crt objects, libc stubs),
#                       about 60 MiB read out of the 0.73 GiB archive
#
# The compilers, aidl and bindgen come from the Trusty tree (scripts/trusty_fetch.sh).
# Usage: scripts/keymint_hal_fetch.sh
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
A17=$ROOT/src/a17
TAG=android-17.0.0_r2
BASE=https://android.googlesource.com
DEVICE_TF=https://ci.android.com/builds/submitted/17174557/aosp_cf_arm64_only_phone-userdebug/latest/raw/aosp_cf_arm64_only_phone-target_files-17174557.zip
NDK_ZIP=https://dl.google.com/android/repository/android-ndk-r29-linux.zip

# third-party crates of the HAL and its libraries (android-crates-io names)
CRATES="aho-corasick android_log-sys android_logger anstyle async-trait bitflags cfg-if ciborium
ciborium-io ciborium-ll clap clap_builder clap_derive clap_lex coset downcast-rs enumn env_filter
half heck hex libc log memchr memoffset nix once_cell proc-macro2 quote regex regex-automata
regex-syntax serde serde_core serde_derive static_assertions strsim syn thiserror thiserror-impl
unicode-ident zerocopy zerocopy-derive zeroize zeroize_derive"
# crates.io: name version sha256
CRATES_IO="cfg_aliases 0.2.1 613afe47fcd5fac7ccf1db93babcb082c5994d996f20b8b159f2ad1658eb5724
autocfg 1.5.2 107d767ae7f210ff0fc54d5c3a5b82d419af40bac5d038cc0a8a85c1c9720d0c
crunchy 0.2.4 460fbee9c2c2f33933d720630a6a0bac33ba7053db5344fac858d4b8952d77d5"

sparse_repo() {   # path repository [directories...]
  local path=$1 repo=$2; shift 2
  mkdir -p $A17/$path
  cd $A17/$path
  if [ ! -d .git ]; then
    git init -q
    git remote add origin $BASE/$repo
    git config remote.origin.promisor true
    git config remote.origin.partialclonefilter blob:none
  fi
  if [ $# -gt 0 ]; then git sparse-checkout set --cone "$@"; fi
  git fetch -q --depth 1 --filter=blob:none origin refs/tags/$TAG
  git checkout -q --detach FETCH_HEAD
  echo "$path $(git rev-parse HEAD)"
  cd - > /dev/null
}

sparse_repo system/keymint platform/system/keymint
sparse_repo system/core platform/system/core trusty/keymint trusty/libtrusty-rs libcutils/include
sparse_repo system/logging platform/system/logging liblog rust   # aidl_build.sh; rust: the logger crate of the Rust VTS tests
sparse_repo hardware/interfaces platform/hardware/interfaces security/keymint/aidl \
  security/secureclock/aidl security/sharedsecret/aidl security/rkp/aidl
sparse_repo frameworks/native platform/frameworks/native libs/binder/rust libs/binder/ndk
sparse_repo external/rust/android-crates-io platform/external/rust/android-crates-io \
  $(for c in $CRATES; do echo crates/$c; done)
# for scripts/gatekeeper_storage_build.sh, what the Trusty tree does not have: libfstab, the GSI
# header, the wakelock library and the vold and suspend interfaces
sparse_repo system/fs/fs_mgr platform/system/fs/fs_mgr libfstab include libdm libstorage_literals
sparse_repo system/gsid platform/system/gsid include
sparse_repo hardware/libhardware_legacy platform/hardware/libhardware_legacy include
sparse_repo system/hardware/interfaces platform/system/hardware/interfaces suspend/aidl vold
# the SELinux policy compiler for the host (scripts/secilc_build.sh): scripts/trusty_hals_build.sh
# precompiles the policy of the security VM configuration as the Android build does
sparse_repo external/selinux platform/external/selinux libsepol secilc
# for scripts/vts_build.sh: the VINTF test helper of the VTS tests and the headers it needs
sparse_repo system/libvintf platform/system/libvintf include libaidlvintf_test_helper
sparse_repo system/tools/hidl platform/system/tools/hidl utils/include metadata/include
# for the KeyMint VTS (scripts/vts_build.sh): jsoncpp headers (the device's libjsoncpp.so is linked)
# and libavb with its user-space part
sparse_repo external/jsoncpp platform/external/jsoncpp include
sparse_repo external/avb platform/external/avb libavb libavb_user libavb_ab
# libcppbor of the release (system/libcppbor; the Trusty tree has the older external/libcppbor,
# without Item::asBool)
sparse_repo system/libcppbor platform/system/libcppbor
# the rdroidtest harness of the Rust VTS tests; hwtrust (the DICE chain and CSR checks of the
# KeyMint and RKP VTS) with cxx, its C++ bridge (scripts/security_vm_android_build.sh vts)
sparse_repo platform_testing platform/platform_testing libraries/rdroidtest
sparse_repo tools/security platform/tools/security remote_provisioning/hwtrust
sparse_repo external/rust/cxx platform/external/rust/cxx
sparse_repo external/libxml2 platform/external/libxml2 include
sparse_repo system/hardware/interfaces platform/system/hardware/interfaces keystore2/aidl
# the VTS test of the storage encryption, and what it links besides (scripts/vts_build.sh)
sparse_repo test/vts-testcase/kernel platform/test/vts-testcase/kernel encryption
sparse_repo system/extras platform/system/extras ext4_utils
sparse_repo external/lz4 platform/external/lz4 lib
sparse_repo external/lzma platform/external/lzma C

mkdir -p $A17/crates.io
echo "$CRATES_IO" | while read -r name ver sum; do
  d=$A17/crates.io/$name-$ver
  [ -f $d/Cargo.toml ] && continue
  f=$A17/crates.io/$name-$ver.crate
  curl -fsSL -o $f https://static.crates.io/crates/$name/$name-$ver.crate
  echo "$sum  $f" | sha256sum -c --quiet
  tar -xzf $f -C $A17/crates.io
  rm -f $f
  echo "crates.io $name $ver"
done

ZR="python3 -I $ROOT/scripts/zip_remote.py"
mkdir -p $A17/device-libs
[ -f $A17/device-libs/SYSTEM/lib64/libbinder_rpc_unstable.so ] || \
  $ZR get $DEVICE_TF $A17/device-libs 'SYSTEM/lib64/(libbinder_ndk|liblog|libbinder_rpc_unstable)\.so'
[ -f $A17/device-libs/VENDOR/lib64/libbinder.so ] || \
  $ZR get $DEVICE_TF $A17/device-libs 'VENDOR/lib64/(libbinder|libutils|libc\+\+|libbase|libcutils)\.so'
# the system variants, for the VTS tests (scripts/vts_build.sh), which run as system programs
[ -f $A17/device-libs/SYSTEM/lib64/libvintf.so ] || \
  $ZR get $DEVICE_TF $A17/device-libs \
    'SYSTEM/lib64/(libbinder|libutils|libc\+\+|libbase|libcutils|libvintf|libvendorsupport|libcrypto)\.so'
[ -f $A17/device-libs/SYSTEM/lib64/libjsoncpp.so ] || \
  $ZR get $DEVICE_TF $A17/device-libs 'SYSTEM/lib64/libjsoncpp\.so'
[ -f $A17/device-libs/SYSTEM/lib64/libxml2.so ] || \
  $ZR get $DEVICE_TF $A17/device-libs 'SYSTEM/lib64/libxml2\.so'
mkdir -p $ROOT/src/ndk
[ -f $ROOT/src/ndk/android-ndk-r29/source.properties ] || \
  $ZR get $NDK_ZIP $ROOT/src/ndk 'android-ndk-r29/(toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/(include/.+|lib/aarch64-linux-android/(35/[^/]+|libc\+\+_static\.a|libc\+\+abi\.a))|source\.properties|NOTICE)'
du -sh $A17 $ROOT/src/ndk
