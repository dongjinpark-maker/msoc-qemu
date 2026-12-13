#!/bin/bash
# S0: fetch the pinned prebuilt inputs into cf/ (not tracked by git).
# The commands that were run by hand on 2026-12-10. Run as a script on 2026-12-13 (served from
# the download cache of cvd then).
#  - Android images: aosp_cf_arm64_only_phone-userdebug, build 17174557
#  - Host tools: the x86_64 host package of the same build (the arm64 target ships arm64 host binaries)
#  - libasound.so.2 for the bundled QEMU, extracted locally because sudo is not available to agents
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
BUILD=17174557
cvd fetch \
  --default_build=$BUILD/aosp_cf_arm64_only_phone-userdebug \
  --host_package_build=$BUILD/aosp_cf_x86_64_only_phone-userdebug \
  --target_directory=$ROOT/cf/arm64
mkdir -p $ROOT/cf/hostlibs/dl
cd $ROOT/cf/hostlibs/dl
apt download libasound2t64
dpkg -x libasound2t64_*.deb ../root
