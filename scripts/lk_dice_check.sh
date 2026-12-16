#!/bin/bash
# Host check of the bootloader's DICE code (bootloader/lib/dice) against BoringSSL, before it
# runs in LK:
#   1. Ed25519 and HKDF-SHA-512 on random inputs (bootloader/lib/dice/test/crypto_check.c)
#   2. the DICE handover of the pvmfw development path (android/pvmfw/dice_handover.c), built
#      once with open-dice's BoringSSL operations and once with lib/dice's: the two outputs
#      must be the same bytes (Ed25519 signatures are deterministic)
#
# Usage: scripts/lk_dice_check.sh
# Inputs: as scripts/pvmfw_build.sh (Trusty tree, host BoringSSL of a Trusty build, cf/arm64/pvmfw.img).
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
CLANG=$TT/prebuilts/clang/host/linux-x86/clang-r596125/bin/clang
DICE=$TT/external/open-dice
RING=$TT/external/rust/android-crates-io/crates/ring
SSL=$TT/external/boringssl/src
SSLLIB=$ROOT/build/trusty-hafnium/build-msoc-trusty-hafnium/host_libs/libssl-static.a
AVB=$ROOT/src/avb
LIB=$ROOT/bootloader/lib/dice
OUT=${DICE_CHECK_OUT:-$ROOT/build/dice-check}

for f in $CLANG $DICE/src/android.c $RING/crypto/curve25519/curve25519.c $SSLLIB \
         $AVB/libavb/crypto/sha512_impl.c $ROOT/cf/arm64/pvmfw.img; do
    [ -e "$f" ] || { echo "missing: $f" >&2; exit 1; }
done
rm -rf "${OUT:?}"
mkdir -p "$OUT"

CFLAGS="-O2 -std=gnu11 -Wall -Werror -Wno-unused-function"
LK_INC="-I $LIB -I $LIB/include -I $RING/include -I $RING -I $AVB -I $AVB/libavb -I $AVB/libavb/crypto"
LK_SRCS="$LIB/dice_ops.c $LIB/dice_sha512.c $LIB/ed25519.c $RING/crypto/curve25519/curve25519.c $RING/crypto/mem.c
         $AVB/libavb/crypto/sha512_impl.c $AVB/libavb/avb_sysdeps_posix.c"
DICE_INC="-I $DICE/include -I $DICE/include/dice/config/boringssl_ed25519 -I $DICE/include/dice/config/android"
DICE_SRCS="$DICE/src/android.c $DICE/src/cbor_cert_op.c $DICE/src/cbor_reader.c $DICE/src/cbor_writer.c
           $DICE/src/clear_memory.c $DICE/src/dice.c $DICE/src/utils.c"
LINK="-fuse-ld=lld -Wl,--start-group $SSLLIB -Wl,--end-group -lstdc++ -lpthread"

# 1. primitives
$CLANG $CFLAGS -DAVB_COMPILATION -DOPENSSL_NO_ASM $LK_INC $DICE_INC -I $SSL/include \
    $LIB/test/crypto_check.c $LK_SRCS $LINK -o $OUT/crypto_check
$OUT/crypto_check

# 2. the same DICE handover with both sets of operations
python3 -I - $ROOT/cf/arm64/pvmfw.img $OUT/pvmfw.bin <<'EOF'
import struct, sys
img = open(sys.argv[1], 'rb').read()
size, = struct.unpack_from('<I', img, 8)
open(sys.argv[2], 'wb').write(img[4096:4096 + size])
EOF
$CLANG $CFLAGS $DICE_INC -I $SSL/include $ROOT/android/pvmfw/dice_handover.c $DICE_SRCS \
    $DICE/src/boringssl_hash_kdf_ops.c $DICE/src/boringssl_ed25519_ops.c $LINK -o $OUT/handover_boringssl
$CLANG $CFLAGS -DAVB_COMPILATION -DOPENSSL_NO_ASM $LK_INC $DICE_INC -I $SSL/include \
    $ROOT/android/pvmfw/dice_handover.c $DICE_SRCS $LK_SRCS $LINK -o $OUT/handover_lk
for mode in debug normal; do
    $OUT/handover_boringssl $OUT/pvmfw.bin $OUT/boringssl_$mode.cbor $mode > /dev/null
    $OUT/handover_lk $OUT/pvmfw.bin $OUT/lk_$mode.cbor $mode > /dev/null
    if cmp -s $OUT/boringssl_$mode.cbor $OUT/lk_$mode.cbor; then
        echo "DICE handover ($mode): same bytes ($(stat -c %s $OUT/lk_$mode.cbor) B, sha256 $(sha256sum < $OUT/lk_$mode.cbor | cut -c1-16))"
    else
        echo "DICE handover ($mode): DIFFERENT" >&2
        exit 1
    fi
done
