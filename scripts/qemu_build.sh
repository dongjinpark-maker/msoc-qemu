#!/bin/bash
# Build QEMU from src/qemu (upstream with patches/qemu and the msoc machine, see
# scripts/src_fetch.sh) into build/qemu. The wrapper uses build/qemu/qemu-system-aarch64
# when scripts/qemu-wrap/config.sh says QEMU_SELECT=built.
#
# Usage: scripts/qemu_build.sh
#   QEMU_BUILD_DIR=<dir>   build somewhere else. A running device re-executes the binary at
#                          every guest reboot, so do not rebuild build/qemu under it: build
#                          into another directory and move the binary into place.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
B=${QEMU_BUILD_DIR:-$ROOT/build/qemu}
[ -x $ROOT/src/qemu/configure ] || { echo "no src/qemu: run scripts/src_fetch.sh qemu" >&2; exit 1; }
mkdir -p $B
cd $B
[ -f build.ninja ] || $ROOT/src/qemu/configure --target-list=aarch64-softmmu --disable-docs \
    --disable-werror --enable-slirp --enable-fdt=internal --prefix=$ROOT/build/qemu-install
ninja -j"$(nproc)"
ls -la $B/qemu-system-aarch64
