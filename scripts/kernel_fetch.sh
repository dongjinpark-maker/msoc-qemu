#!/bin/bash
# Fetch what an out-of-tree module build for the prebuilt GKI kernel needs (S2), into src/kernel:
#
#   common/     kernel source at the commit the running kernel was built from
#   clang/      the compiler of that build (one version of the prebuilt clang repository)
#   artifacts/  files of the kernel build itself: its .config and the symbol versions
#   hostlibs/   libelf/libdw development files for the kernel's host tools, unpacked from the
#               Ubuntu packages (no sudo needed)
#   trusty-modules/  Trusty's Linux driver (kernel/common-modules/trusty), built by modules/trusty
#
# The kernel of the Cuttlefish image is "6.18.32-android17-5-g7db742ad9d16-ab16041044-4k":
# commit 7db742ad9d16 of kernel/common, Android kernel build 16041044 (target kernel_aarch64).
# Revisions below are the ones that build's manifest (manifest_16041044.xml) records.
#
# Usage: scripts/kernel_fetch.sh        src/kernel is not tracked by git; this reproduces it.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
K=$ROOT/src/kernel
BUILD_ID=16041044
COMMON_REV=7db742ad9d16a7d148b90d8d776f0dcf046bd2c0
CLANG_REPO_REV=663361308e09e4dc3c3b9c5f97c19f9c61e8a0ac
CLANG_VERSION=clang-r584948c          # /proc/version of the running kernel: "based on r584948c"
mkdir -p $K/common $K/clang $K/artifacts $K/hostlibs

# kernel source: one commit, no history
cd $K/common
if [ ! -f Makefile ]; then
  git init -q 2>/dev/null || true
  git remote add origin https://android.googlesource.com/kernel/common 2>/dev/null || true
  git fetch -q --depth 1 origin $COMMON_REV
  git checkout -q FETCH_HEAD
fi
echo "common: $(git rev-parse HEAD)"

# compiler: the repository holds several versions; only the one of this build is checked out
cd $K/clang
if [ ! -x $CLANG_VERSION/bin/clang ]; then
  git init -q 2>/dev/null || true
  git remote add origin https://android.googlesource.com/platform/prebuilts/clang/host/linux-x86 2>/dev/null || true
  git fetch -q --depth 1 --filter=blob:none origin $CLANG_REPO_REV
  git sparse-checkout init --cone
  git sparse-checkout set $CLANG_VERSION
  git checkout -q FETCH_HEAD
fi
echo "clang: $($CLANG_VERSION/bin/clang --version | head -1)"

# build artifacts: configuration and symbol versions (CRCs) of the kernel that is running
cd $K/artifacts
for f in kernel_aarch64_dot_config vmlinux.symvers abi_symbollist system_dlkm.modules.load manifest_$BUILD_ID.xml; do
  [ -s $f ] || curl -sS -L --fail --max-time 600 -o $f \
    "https://ci.android.com/builds/submitted/$BUILD_ID/kernel_aarch64/latest/raw/$f"
done
ls -la kernel_aarch64_dot_config vmlinux.symvers | awk '{print "artifact:", $9, $5}'

# host libraries for scripts/gendwarfksyms and tools/bpf/resolve_btfids: headers and the
# unversioned .so links of libelf, libdw and zstd, unpacked next to the system's runtime libraries
cd $K/hostlibs
if [ ! -f root/usr/include/libelf.h ]; then
  apt-get download -q libelf-dev libdw-dev libzstd-dev > /dev/null
  for d in *.deb; do dpkg -x $d root; done
  rm -f *.deb
fi
# the packages' unversioned links point at runtime libraries next to them; those are in the
# system directory, so link them here
for so in root/usr/lib/x86_64-linux-gnu/*.so; do
  t=$(readlink $so)
  [ -e root/usr/lib/x86_64-linux-gnu/$t ] || ln -sf /usr/lib/x86_64-linux-gnu/$t root/usr/lib/x86_64-linux-gnu/$t
done
ls root/usr/include/libelf.h root/usr/include/elfutils/libdw.h

# Trusty's Linux driver, an out-of-tree module source of its own (modules/trusty builds it):
# kernel/common-modules/trusty, branch main-kernel-2026 (the one for kernels of this
# generation), head of 2026-10-15
TRUSTY_MODULES_REV=753a37b7fde455153b4ea95b7e13da4fc7b5ea55
mkdir -p $K/trusty-modules
cd $K/trusty-modules
if [ "$(git rev-parse -q --verify HEAD 2>/dev/null)" != "$TRUSTY_MODULES_REV" ]; then
  git init -q 2>/dev/null || true
  git remote add origin https://android.googlesource.com/kernel/common-modules/trusty 2>/dev/null || true
  git fetch -q --depth 1 origin $TRUSTY_MODULES_REV
  git checkout -q FETCH_HEAD
fi
echo "trusty-modules: $(git rev-parse HEAD)"
# the project's changes to it: patches/kernel-trusty-modules/*.patch
for p in $ROOT/patches/kernel-trusty-modules/*.patch; do
  [ -e "$p" ] || continue
  if git apply --reverse --check "$p" 2>/dev/null; then
    echo "  already applied: $(basename "$p")"
  else
    git apply "$p"
    echo "  applied: $(basename "$p")"
  fi
done
du -sh $K | cut -f1
