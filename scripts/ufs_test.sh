#!/bin/bash
# Test the UFS block of the machine (machine/hw/arm/msoc_ufs.c) and the UFS host driver
# (modules/ufs_exynos) without Android: the prebuilt GKI kernel, started directly by QEMU with
# the driver and a small init (tests/ufs/init.c).
#
# Usage: scripts/ufs_test.sh [test,test...]    default: rw,parallel,idle,rpmb,crypt
#        "rpmb" (the RPMB unit, through the module modules/sg) is run on a new RPMB drive; a
#        second start of the machine then checks what the drive has kept
#        "crypt" (inline encryption) is followed by a check of the disk image on the host, with
#        the AES-XTS of the Python package "cryptography". With a driver for wrapped keys (the
#        default, modules/ufs_exynos/module.conf) the host makes them (tests/fmp/fmp_kw.py) and
#        modules/msoc_fmp_test gives FMP the wrapping key
#        "crypt_speed" compares plain and encrypted transfers; with
#        DEVICE_OPTS=crypto-slots=0 the guest's CPU does the encryption
#   QEMU=<binary>       default build/qemu/qemu-system-aarch64
#   UFS_KO=<file>       default build/modules/ufs_exynos/ufs-exynos-core.ko
#   OUT=<dir>           where the initramfs, the disk image and the log go (default
#                       build/ufs-test)
#   DEVICE_OPTS=<list>  properties of the UFS controller, e.g.
#                       "x-fault-inject-tag=3,x-fault-inject-mode=abort-success"
#   KEEP_LOG=1          show the whole kernel log
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
QEMU=${QEMU:-$ROOT/build/qemu/qemu-system-aarch64}
OUT=${OUT:-$ROOT/build/ufs-test}
TESTS=${1:-rw,parallel,idle,rpmb,crypt}
KO=${UFS_KO:-$ROOT/build/modules/ufs_exynos/ufs-exynos-core.ko}
[ -f $KO ] || { echo "run scripts/ko_build.sh ufs_exynos first" >&2; exit 1; }
mkdir -p $OUT/root/{proc,sys,dev}
aarch64-linux-gnu-gcc -static -O2 -Wall -o $OUT/root/init $ROOT/tests/ufs/init.c
cp $KO $OUT/root/ufs-exynos-core.ko
rm -f $OUT/root/{blobs,fmp_args,msoc_fmp_test.ko}
KEYS=raw; grep -q "HW_KEYS_IN_CUSTOM_KEYSLOT FMP_MODE" $KO && KEYS=wrapped
echo "driver for $KEYS keys"
if [ $KEYS = wrapped ]; then
  cp $ROOT/build/modules/msoc_fmp_test/msoc_fmp_test.ko $OUT/root/
  python3 -B - $ROOT/tests/fmp $OUT/root <<'P'
import os, sys
sys.path.insert(0, sys.argv[1])
import fmp_kw
# the good keys, then those of tests/ufs/crypt.h (BLOB_...)
pbk, iv, secret = os.urandom(32), os.urandom(12), os.urandom(32)
blobs = [bytearray(fmp_kw.eph_blob(bytes([n]) * 32, pbk, iv, secret)) for n in range(41)]
blobs += [bytearray(blobs[0]), fmp_kw.eph_blob(bytes(32), os.urandom(32), iv, secret),
          bytearray(blobs[0])]
blobs[41][33] ^= 0x10
blobs[43][100] ^= 0x10
open(sys.argv[2] + "/blobs", "wb").write(b"".join(blobs))
open(sys.argv[2] + "/fmp_args", "w").write(f"pbk={pbk.hex()} iv={iv.hex()}")
P
fi
rm -f $OUT/root/sg.ko
case ",$TESTS," in *,rpmb,*) cp $ROOT/build/modules/sg/sg.ko $OUT/root/ ;; esac
(cd $OUT/root && find . | cpio -o -H newc --quiet) > $OUT/initrd.cpio
python3 - $ROOT/cf/arm64/boot.img $OUT/Image <<'P'
import struct, sys
d = open(sys.argv[1], "rb").read()
open(sys.argv[2], "wb").write(d[4096:4096 + struct.unpack("<I", d[8:12])[0]])
P
truncate -s 256M $OUT/lu0.img
truncate -s 64M $OUT/lu1.img
rm -f $OUT/rpmb.img; truncate -s $((16 * 1024 * 1024 + 4096)) $OUT/rpmb.img
gopt=()
IFS=, read -ra opts <<< "${DEVICE_OPTS:-}"
for o in "${opts[@]}"; do [ -n "$o" ] && gopt+=(-global "msoc-ufs.$o"); done
run() {   # tests, console log
  rm -f $OUT/qemu.log
  timeout -k 5 ${TIMEOUT:-180} $QEMU -M msoc,secure=off,ufs=on,subsys=off -cpu max,pauth=off -smp 4 -m 1G \
    -accel tcg,thread=multi -display none -nodefaults -no-reboot -serial file:$2 \
    -kernel $OUT/Image -initrd $OUT/initrd.cpio \
    -append "console=ttyAMA0 loglevel=7 ufs_test=$1" \
    -drive if=none,id=lu0,file=$OUT/lu0.img,format=raw -device ufs-lu,bus=ufs-bus.0,drive=lu0,lun=0 \
    -drive if=none,id=lu1,file=$OUT/lu1.img,format=raw -device ufs-lu,bus=ufs-bus.0,drive=lu1,lun=1 \
    -drive if=none,id=rpmb,file=$OUT/rpmb.img,format=raw -device ufs-rpmb,bus=ufs-bus.0,drive=rpmb \
    -trace ufs_crypto_key -D $OUT/qemu.log ${gopt[@]+"${gopt[@]}"} ${QEMU_ARGS:-} 2>&1 || echo "QEMU ended with $?"
  if [ -n "${KEEP_LOG:-}" ]; then cat $2; else
    grep -a -E "^(PASS|FAIL|unit|RESULT)" $2 || tail -40 $2
  fi
  grep -a -q "^RESULT PASS" $2
}
run $TESTS $OUT/console.log
case ",$TESTS," in *,crypt,*)
  echo "keys put into the slots of the controller: $(grep -c ufs_crypto_key $OUT/qemu.log)"
  # tests/ufs/crypt.h: key number 0, block 0 has data unit number 0xffffff9c, seed 77
  python3 -B - $OUT/lu0.img $KEYS $ROOT/tests/fmp <<'P'
import struct, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
key = bytes((i * 3 + 1) & 0xff for i in range(64))
if sys.argv[2] == "wrapped":
    sys.path.insert(0, sys.argv[3])
    import fmp_kw
    key = fmp_kw.derive(bytes(32))[0]
def fill(block, seed):
    x = seed ^ (block * 2654435761 & 0xffffffff) ^ 0x5a5a5a5a
    out = []
    for _ in range(1024):
        x ^= x << 13 & 0xffffffff; x ^= x >> 17; x ^= x << 5 & 0xffffffff
        out.append(x)
    return struct.pack("<1024I", *out)
bad = 0
with open(sys.argv[1], "rb") as f:
    for b in range(1024):
        d = Cipher(algorithms.AES(key), modes.XTS((0xffffff9c + b).to_bytes(16, "little"))).decryptor()
        bad += d.update(f.read(4096)) + d.finalize() != fill(b, 77)
print(f"{'FAIL' if bad else 'PASS'}  disk image decrypted on the host: {bad} of 1024 blocks differ")
sys.exit(bad != 0)
P
esac
case ",$TESTS," in *,rpmb,*) run rpmb_kept $OUT/console2.log ;; esac
