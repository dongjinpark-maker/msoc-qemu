#!/bin/bash
# pvmfw image for the AVF development path: pvmfw.bin with its configuration data appended.
#
# pvmfw is the first code of every protected VM (packages/modules/Virtualization/guest/pvmfw).
# Its loader appends configuration data at the next 4 KiB boundary behind the binary
# (README "Configuration Data"): a header (magic "pvmf", version, total size, flags, one
# offset/size pair per entry) and the blobs. Version 1.0 has two entries, the DICE handover
# (mandatory) and a debug policy DTBO (left empty here).
#
# On a device the bootloader does this and hands the result to pKVM in a reserved memory
# region. On the development path (also used by AOSP's QEMU Trusty product,
# device/generic/trusty) the file is given to AVF through the property hypervisor.pvmfw.path
# and crosvm loads it into the VM (--protected-vm-with-firmware). That path does not protect
# pvmfw from the host; it is a step towards the bootloader doing it.
#
#   1. pvmfw.bin from the kernel field of cf/arm64/pvmfw.img (boot image header v3), the
#      pvmfw of the Android build this device runs
#   2. dice_handover (android/pvmfw/dice_handover.c) with open-dice from the Trusty tree,
#      linked against the host BoringSSL the Trusty build made
#   3. the image: pvmfw.bin, zero padding to 4 KiB, configuration data
#
# Usage: scripts/pvmfw_build.sh [debug|normal]   (DICE mode, default debug: the device is
#        unlocked, verified boot state orange)
#   -> build/pvmfw/pvmfw_msoc.img
# Inputs: scripts/s0_fetch.sh (cf/), scripts/trusty_fetch.sh, and a Trusty build
#         (TRUSTY_OUT=build/trusty-hafnium scripts/trusty_build.sh msoc-trusty-hafnium) for
#         host_libs/libssl-static.a.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
TT=$ROOT/src/trusty
OUT=${PVMFW_OUT:-$ROOT/build/pvmfw}
MODE=${1:-debug}
CLANG_DIR=$TT/prebuilts/clang/host/linux-x86/clang-r596125
DICE=$TT/external/open-dice
SSL=$TT/external/boringssl/src
SSLLIB=$ROOT/build/trusty-hafnium/build-msoc-trusty-hafnium/host_libs/libssl-static.a
IMG=$ROOT/cf/arm64/pvmfw.img

for f in $CLANG_DIR/bin/clang $DICE/src/android.c $SSL/include/openssl/sha.h $SSLLIB $IMG; do
    [ -e "$f" ] || { echo "missing: $f" >&2; exit 1; }
done
case $MODE in debug|normal) ;; *) echo "mode: debug or normal" >&2; exit 2 ;; esac

rm -rf "$OUT"
mkdir -p "$OUT"

# 1. pvmfw.bin
python3 -I - "$IMG" "$OUT/pvmfw.bin" <<'EOF'
import struct, sys
img = open(sys.argv[1], 'rb').read()
if img[:8] != b'ANDROID!':
    sys.exit('pvmfw.img: no boot image header')
kernel_size, = struct.unpack_from('<I', img, 8)
version, = struct.unpack_from('<I', img, 40)
if version < 3:
    sys.exit(f'pvmfw.img: header version {version}, expected 3 or 4')
# v3/v4: the header is one 4096-byte page and the kernel follows it
binary = img[4096:4096 + kernel_size]
if len(binary) != kernel_size:
    sys.exit('pvmfw.img: truncated')
open(sys.argv[2], 'wb').write(binary)
print(f'pvmfw.bin: {kernel_size} bytes')
EOF

# 2. DICE handover
DICE_SRCS="android.c boringssl_hash_kdf_ops.c boringssl_ed25519_ops.c cbor_cert_op.c
           cbor_reader.c cbor_writer.c clear_memory.c dice.c utils.c"
$CLANG_DIR/bin/clang -O2 -std=c11 -Wall -Werror \
    -I $DICE/include -I $DICE/include/dice/config/boringssl_ed25519 \
    -I $DICE/include/dice/config/android -I $SSL/include \
    $ROOT/android/pvmfw/dice_handover.c $(for s in $DICE_SRCS; do echo $DICE/src/$s; done) \
    -fuse-ld=lld -Wl,--start-group $SSLLIB -Wl,--end-group -lstdc++ -lpthread \
    -o $OUT/dice_handover
$OUT/dice_handover $OUT/pvmfw.bin $OUT/dice_handover.cbor $MODE

# 3. image
python3 -I - "$OUT/pvmfw.bin" "$OUT/dice_handover.cbor" "$OUT/pvmfw_msoc.img" <<'EOF'
import struct, sys
binary = open(sys.argv[1], 'rb').read()
dice = open(sys.argv[2], 'rb').read()
align = lambda n, a: (n + a - 1) // a * a
# header: magic, version (major << 16 | minor), total size, flags; then (offset, size) pairs,
# offsets from the start of the header; blobs 8-byte aligned
MAGIC = int.from_bytes(b'pvmf', 'little')
VERSION = (1 << 16) | 0
entries = [dice, b'']                      # 1.0: DICE handover, debug policy
head = 16 + 8 * len(entries)
body, table, off = b'', [], align(head, 8)
for blob in entries:
    if blob:
        table.append((off, len(blob)))
        body += blob + b'\0' * (align(len(blob), 8) - len(blob))
        off += align(len(blob), 8)
    else:
        table.append((0, 0))
total = align(head, 8) + len(body)
config = struct.pack('<IIII', MAGIC, VERSION, total, 0)
config += b''.join(struct.pack('<II', o, s) for o, s in table)
config += b'\0' * (align(head, 8) - head) + body
assert len(config) == total
image = binary + b'\0' * (align(len(binary), 4096) - len(binary)) + config
open(sys.argv[3], 'wb').write(image)
print(f'pvmfw_msoc.img: {len(image)} bytes (binary {len(binary)}, config {total} at '
      f'{align(len(binary), 4096):#x})')
EOF
