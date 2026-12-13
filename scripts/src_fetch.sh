#!/bin/bash
# Fetch the third-party sources under src/ at the pinned revisions and apply the patches kept
# in patches/<name>/. src/ is not tracked by git; this script is what reproduces it.
#
# Usage: scripts/src_fetch.sh [qemu] [lk] [lk-exynos] [avb] [tfa] [mbedtls] [wycheproof]
#        (no argument: all)
# An existing src/<name> is left alone except for applying patches that are not applied yet.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository

fetch() {   # name url revision
  local name=$1 url=$2 rev=$3 dir=$ROOT/src/$1
  if [ ! -d "$dir/.git" ]; then
    mkdir -p "$dir"
    git -C "$dir" init -q
    git -C "$dir" remote add origin "$url"
    git -C "$dir" fetch -q --depth 1 origin "$rev"
    git -C "$dir" checkout -q FETCH_HEAD
  fi
  echo "$name: $(git -C "$dir" rev-parse HEAD)"
  for p in "$ROOT"/patches/"$name"/*.patch; do
    [ -e "$p" ] || continue
    if git -C "$dir" apply --reverse --check "$p" 2>/dev/null; then
      echo "  already applied: $(basename "$p")"
    else
      git -C "$dir" apply "$p"
      echo "  applied: $(basename "$p")"
    fi
  done
}

# One file, checked against a known SHA-256.
fetch_file() {   # name file url sha256
  local f=$ROOT/src/$1/$2
  mkdir -p "$ROOT/src/$1"
  [ -f "$f" ] || curl -sfL -A curl -o "$f" "$3"
  echo "$4  $f" | sha256sum -c --quiet - && echo "$1: $2"
}

# Project code that is built inside a third-party tree is linked into it.
link() {    # path inside src/, target relative to the project root
  local dst=$ROOT/src/$1 src=$ROOT/$2
  [ -d "$(dirname "$dst")" ] || return 0
  ln -sfn "$(realpath --relative-to="$(dirname "$dst")" "$src")" "$dst"
  echo "  linked: src/$1 -> $2"
}

want=("$@"); [ ${#want[@]} -eq 0 ] && want=(qemu lk lk-exynos avb tfa mbedtls wycheproof)
for n in "${want[@]}"; do
  case "$n" in
    # QEMU v11.1.0 (S3a). Build: see plan.md.
    qemu)      fetch qemu https://gitlab.com/qemu-project/qemu.git 84f07211cc5b4fc6a371559bf8a5de4fb068e648
               link qemu/hw/arm/msoc.c machine/hw/arm/msoc.c ;;
    # upstream LK, base of the bootloader (S3b/S3c). Build: scripts/lk_build.sh
    lk)        fetch lk https://github.com/littlekernel/lk.git 40e76e412bbb9cb02a8d5ffa3f7847d6d24a5b68 ;;
    # Exynos850 LK (branch linaro-e850-96-android-t): reference for the boot flow port
    lk-exynos) fetch lk-exynos https://gitlab.com/Linaro/96boards/e850-96/lk.git 9b5a6ce329a6496ae8c87c762836b464e98dacd1 ;;
    # AOSP external/avb: libavb for the bootloader (bootloader/lib/libavb)
    avb)       fetch avb https://android.googlesource.com/platform/external/avb 8b471bd82eecc04e646e82e5f741cb83326b9ae4 ;;
    # Trusted Firmware-A v2.14.0: BL1/BL2/BL31 of the EL3 chain (S3d). Build: scripts/tfa_build.sh
    tfa)       fetch tfa https://git.trustedfirmware.org/TF-A/trusted-firmware-a.git 1d5aa939bc8d3d892e2ed9945fa50e36a1a924cc
               link tfa/plat/msoc tfa/plat/msoc ;;
    # Mbed TLS 3.6.5 (the version TF-A v2.14 names): the other ECDSA P-384 backend of the
    # msoc boot stages (MSOC_P384_IMPL=mbedtls, tfa/plat/msoc/msoc_mbedtls_crypto.c) and the
    # reference of scripts/fw_crypto_test.py
    mbedtls)   fetch mbedtls https://github.com/Mbed-TLS/mbedtls.git e185d7fd85499c8ce5ca2a54f5cf8fe7dbe3f8df ;;
    # Wycheproof test vectors for ECDSA P-384 with SHA-384, r and s as fixed-size numbers
    # (the file as it was on the main branch on 2026-12-13): scripts/fw_crypto_test.py --wycheproof
    wycheproof) fetch_file wycheproof ecdsa_secp384r1_sha384_p1363_test.json \
                 https://raw.githubusercontent.com/C2SP/wycheproof/main/testvectors_v1/ecdsa_secp384r1_sha384_p1363_test.json \
                 e27344bf6daae75fa19663620883809f91c79fc4b4420eff9eae8036b34476be ;;
    *) echo "unknown source: $n" >&2; exit 1 ;;
  esac
done
