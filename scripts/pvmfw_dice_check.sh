#!/bin/bash
# Check the DICE handover the bootloader gave pvmfw (bootloader/app/exynos_main/boot/pvmfw.c)
# by making it again on the host with open-dice's BoringSSL operations.
#
# The bootloader logs the vbmeta digest (androidboot.vbmeta.digest), the DICE mode and the
# SHA-512 of the certificate chain it handed over ("pvmfw: DICE chain N bytes, sha512 ...").
# With the same pvmfw.bin, vbmeta digest and AVB public key the host must reach the same
# chain: same UDS, same inputs, deterministic Ed25519.
#
# Only for a boot that started from the public test UDS (firmware without a TEE). With the TEE
# the bootloader starts from the CDIs Trusty's hwbcc gives it, which are secret to the device:
# nothing to compare on the host, and the script says so.
#
# Usage: scripts/pvmfw_dice_check.sh <console log of a boot> [pvmfw.img]
#        (the device's kernel.log, or the output of scripts/lk_run_standalone.sh)
# Inputs: as scripts/pvmfw_build.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
LOG=${1:?usage: $0 <console log> [pvmfw.img]}
IMG=${2:-$ROOT/cf/arm64/pvmfw.img}
TT=$ROOT/src/trusty
CLANG=$TT/prebuilts/clang/host/linux-x86/clang-r596125/bin/clang
DICE=$TT/external/open-dice
SSL=$TT/external/boringssl/src
SSLLIB=$ROOT/build/trusty-hafnium/build-msoc-trusty-hafnium/host_libs/libssl-static.a
W=$(mktemp -d)
trap 'rm -rf "${W:?}"' EXIT

DIGEST=$(grep -a -o 'androidboot.vbmeta.digest=[0-9a-f]*' "$LOG" | tail -1 | cut -d= -f2)
MODE=$(grep -a -o 'pvmfw: DICE mode [a-z]*' "$LOG" | tail -1 | awk '{sub(",", "", $4); print $4}')
if grep -a -q 'pvmfw: DICE mode [a-z]*, from the TEE' "$LOG"; then
  echo "the bootloader started from the TEE's DICE (hwbcc): its CDIs are secret, nothing to compare"
  exit 0
fi
LK_SUM=$(grep -a -o 'pvmfw: DICE chain [0-9]* bytes, sha512 [0-9a-f]*' "$LOG" | tail -1 | awk '{print $7}')
[ -n "$DIGEST" ] && [ -n "$MODE" ] && [ -n "$LK_SUM" ] || { echo "no pvmfw DICE lines in $LOG" >&2; exit 1; }

# pvmfw.bin from the boot image v3 the partition holds; the AVB key from the bootloader's header
python3 -I - "$IMG" "$ROOT/bootloader/app/exynos_main/boot/avb_root_pubkey.h" "$W" <<'EOF'
import re, struct, sys
img = open(sys.argv[1], 'rb').read()
size, = struct.unpack_from('<I', img, 8)
open(sys.argv[3] + '/pvmfw.bin', 'wb').write(img[4096:4096 + size])
body = open(sys.argv[2]).read().split('{', 1)[1].split('}', 1)[0]
open(sys.argv[3] + '/avb_key.bin', 'wb').write(bytes(int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})', body)))
EOF

DICE_SRCS="android.c boringssl_hash_kdf_ops.c boringssl_ed25519_ops.c cbor_cert_op.c cbor_reader.c
           cbor_writer.c clear_memory.c dice.c utils.c"
$CLANG -O2 -std=c11 -Wall -Werror \
    -I $DICE/include -I $DICE/include/dice/config/boringssl_ed25519 \
    -I $DICE/include/dice/config/android -I $SSL/include \
    $ROOT/android/pvmfw/dice_handover.c $(for s in $DICE_SRCS; do echo $DICE/src/$s; done) \
    -fuse-ld=lld -Wl,--start-group $SSLLIB -Wl,--end-group -lstdc++ -lpthread -o $W/dice_handover
$W/dice_handover $W/pvmfw.bin $W/handover.cbor "$MODE" "$DIGEST" $W/avb_key.bin > /dev/null

# the chain follows the two CDIs: map header, then two entries of key + bstr(32)
HOST_SUM=$(python3 -I -c 'import hashlib,sys; d=open(sys.argv[1],"rb").read(); print(hashlib.sha512(d[1+2*35+1:]).hexdigest()[:16])' $W/handover.cbor)
echo "vbmeta digest $DIGEST, mode $MODE"
echo "chain sha512: bootloader $LK_SUM, host $HOST_SUM"
[ "$LK_SUM" = "$HOST_SUM" ] && echo "same" || { echo "DIFFERENT" >&2; exit 1; }
