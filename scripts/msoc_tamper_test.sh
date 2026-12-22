#!/bin/bash
# Negative tests of the msoc signature check (S3f): each case changes the boot storage image
# and expects the boot to stop at the stage that verifies the changed slot. The console names
# the stages as the Exynos chain does: iROM (TF-A BL1), EPBL (TF-A BL2, at EL3), EL3_Monitor
# (TF-A BL31). The iROM checks fwbl1 and epbl; EPBL checks bl2 and everything behind it.
# BL1 only jumps to EPBL. BL2 is a block EPBL runs at non-secure EL1 and that returns by SMC.
# Seven more cases put a correctly signed block of test code in the place of BL1, EPBL or
# BL2, to see that the boot really depends on them and where BL2 runs.
#
# Usage: scripts/msoc_tamper_test.sh          (after scripts/tfa_build.sh msoc)
#        BOOT_STORAGE=flash scripts/msoc_tamper_test.sh
# Runs QEMU with the firmware only (no disks); a few seconds per case. The boot storage is the
# UFS device's boot unit A (B holds the unchanged image), or the flash with BOOT_STORAGE=flash.
# QEMU_BIN names another QEMU, MSOC_OUT and LK_OUT name
# the firmware under test when it was built somewhere else than build/msoc and build/lk-msoc.
# The secure-world slots that are checked follow the configuration (machine.conf).
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
MS=${MSOC_OUT:-$ROOT/build/msoc}     # firmware under test (rom.bin, boot0.img, slots, machine.conf)
IMG=$ROOT/scripts/msoc_image.py
QEMU=${QEMU_BIN:-$ROOT/build/qemu/qemu-system-aarch64}
W=$(mktemp -d)
trap 'rm -rf $W' EXIT
fail=0

. $MS/machine.conf               # GIC version and CPU options the firmware was built for
GICV=$MSOC_GIC_VERSION
BOOT_STORAGE=${BOOT_STORAGE:-ufs}
case "$BOOT_STORAGE" in ufs|flash) ;; *) echo "BOOT_STORAGE is ufs or flash" >&2; exit 1 ;; esac

ufs_boot_units() {   # image in unit 4, image in unit 5, boot id (1 = A, 2 = B) of unit 4
  echo "-drive if=none,id=u4,format=raw,readonly=on,file=$1 -device ufs-lu,bus=ufs-bus.0,drive=u4,lun=4,boot-lun-id=$3" \
       "-drive if=none,id=u5,format=raw,readonly=on,file=$2 -device ufs-lu,bus=ufs-bus.0,drive=u5,lun=5,boot-lun-id=$((3 - $3))"
}

run() {   # boot storage image [QEMU arguments in place of the usual boot storage] -> console output of an 8 second run
  local m="" st="-drive if=pflash,unit=1,format=raw,readonly=on,file=$1"
  if [ $BOOT_STORAGE = ufs ]; then
    m=,ufs=on,boot-storage=ufs
    st=$(ufs_boot_units $1 $MS/boot0.img 1)
  fi
  shift
  [ $# -gt 0 ] && st="$*"
  timeout -k 3 8 $QEMU -machine msoc,gic-version=$GICV$m -cpu max${MSOC_CPU_OPTS:+,$MSOC_CPU_OPTS} -smp ${MSOC_CPUS:-4} -m 1024 -nographic -monitor none \
    -no-reboot -bios ${ROM:-$MS/rom.bin} $st < /dev/null 2>/dev/null | tr -d '\r'
}

check() {  # name, output file, text that must appear, text that must not appear
  if grep -a -q -- "$3" $2 && ! grep -a -q -- "$4" $2; then
    echo "PASS  $1"
  else
    echo "FAIL  $1   (want '$3', must not see '$4')"; fail=1
  fi
  grep -a -E "SB:|ERROR|iROM: UFS|iROM: Booting|EPBL: [Be]|BL2: |welcome to lk" $2 | sed 's/^/        /'
}

flip() {   # in file, out file, byte offset: invert one byte
  cp $1 $2
  python3 - $2 $3 <<'PY'
import sys
p, off = sys.argv[1], int(sys.argv[2], 0)
with open(p, "r+b") as f:
    f.seek(off); b = f.read(1); f.seek(off); f.write(bytes([b[0] ^ 0xff]))
PY
}

set_word() {   # in file, out file, byte offset, value: write a little-endian 32-bit word
  python3 -c 'import sys
b = bytearray(open(sys.argv[1], "rb").read()); o = int(sys.argv[3])
b[o:o + 4] = int(sys.argv[4]).to_bytes(4, "little"); open(sys.argv[2], "wb").write(b)' "$@"
}

slot_off() { $IMG layout | awk -v n=$1 '$1==n {print $5}'; }
slot_size() { $IMG layout | awk -v n=$1 '$1==n {print $7}'; }

boot0_with() {   # out file, slot name, slot file: the boot storage with one slot replaced
  local list="" s
  for s in fwbl1 epbl bl2 esca_phy0 esca_app bootloader el3_mon $SEC_SLOTS; do
    [ $s = $2 ] && list="$list $s=$3" || list="$list $s=$MS/$s.slot"
  done
  $IMG boot0 --out $1 $list > /dev/null
}

# the secure-world slots of the configuration
case "$MSOC_SECURE_OS" in
  trusty)  SEC_SLOTS="tzsw" ;;                                  # secure OS as BL32
  hafnium) SEC_SLOTS="spmc tos_fw_config tb_fw_config tzsw" ;;  # SPMC, its manifests, partition
  *)       SEC_SLOTS="" ;;
esac

# 0. unchanged image: all signatures good, bootloader starts
run $MS/boot0.img > $W/out0
check "unchanged image boots" $W/out0 "welcome to lk" "signature verification failed"

# 1-5. one byte changed inside each image. "next" is the line of the stage that must not start.
for s in fwbl1 epbl bl2 bootloader el3_mon; do
  case $s in
    fwbl1) off=0x4;    next="EPBL: v" ;;
    epbl)  off=0x1000; next="EPBL: v" ;;
    bl2)   off=0x4;    next="BL2: system" ;;
    *)     off=0x1000; next="EL3_Monitor: v" ;;
  esac
  flip $MS/boot0.img $W/b.img $(( $(slot_off $s) + off ))
  run $W/b.img > $W/out
  check "$s: image byte changed" $W/out "SB: $s: signature verification failed" "$next"
done

# UFS: which unit the boot ROM reads is decided by the units' boot ids, not by their numbers,
# and a boot storage that is missing or empty ends the boot in the boot ROM
if [ $BOOT_STORAGE = ufs ]; then
  flip $MS/boot0.img $W/b.img $(( $(slot_off fwbl1) + 4 ))
  run - $(ufs_boot_units $W/b.img $MS/boot0.img 2) > $W/out
  check "boot unit A is unit 5, unit 4 (B) is damaged" $W/out "welcome to lk" "signature verification failed"
  run - $(ufs_boot_units $MS/boot0.img $W/b.img 2) > $W/out
  check "boot unit A is unit 5 and damaged" $W/out "SB: fwbl1: signature verification failed" "EPBL: v"
  run - -drive if=none,id=u5,format=raw,readonly=on,file=$MS/boot0.img -device ufs-lu,bus=ufs-bus.0,drive=u5,lun=5,boot-lun-id=2 > $W/out
  check "only boot unit B exists" $W/out "boot unit B" "signature verification failed"
  run - -drive if=none,id=u4,format=raw,readonly=on,file=$MS/boot0.img -device ufs-lu,bus=ufs-bus.0,drive=u4,lun=4 > $W/out
  check "no boot unit" $W/out "ERROR: *UFS: boot unit failed" "SB: fwbl1"
  unit_a="-device ufs-lu,bus=ufs-bus.0,drive=u4,lun=4,boot-lun-id=1"
  truncate -s 32M $W/empty.img
  run - -drive if=none,id=u4,format=raw,readonly=on,file=$W/empty.img $unit_a > $W/out
  check "empty boot unit" $W/out "SB: fwbl1: sign type 0" "EPBL: v"
  head -c $(( $(slot_off epbl) )) $MS/boot0.img > $W/short.img
  run - -drive if=none,id=u4,format=raw,readonly=on,file=$W/short.img $unit_a > $W/out
  check "boot unit ends before the epbl slot" $W/out "ERROR: *UFS: " "SB: epbl: signature OK"
fi

# BL1 and EPBL are executed: a correctly signed block made of "b ." only, which loops
# wherever it is entered, put in place of each, keeps the next stage from starting
VALID_KEY=$ROOT/build/msoc/keys/$MSOC_SIGN_ALG/root0.pem
signed_block() {   # slot name, assembly text: boot storage $W/b.img with that code in the slot
  printf '%s\n' "$2" | aarch64-linux-gnu-as -o $W/blk.o - && aarch64-linux-gnu-objcopy -O binary $W/blk.o $W/blk.bin
  $IMG sign --key $VALID_KEY --in $W/blk.bin --out $W/blk.slot --slot $1 > /dev/null
  boot0_with $W/b.img $1 $W/blk.slot
}
signed_block fwbl1 'b .'
run $W/b.img > $W/out
check "fwbl1: signed block that does not pass control on" $W/out "iROM: Booting BL1" "EPBL: v"
signed_block epbl 'b .'
run $W/b.img > $W/out
check "epbl: signed block that does not pass control on" $W/out "iROM: Booting BL1" "SB: bl2:"

# BL2 is executed, EPBL waits for its SMC, and BL2 is in the non-secure world. The first
# block only comes back, the way BL2 does, and the boot goes on. The others keep EPBL from
# going on: one never comes back, one comes back with another function id, one first reads
# the internal RAM (secure only on this machine; the abort is taken at EL1, where nothing
# handles it), and one first reads a pointer authentication key, which traps to EL3.
DONE=$(echo MSOC_SMC_BL2_DONE | aarch64-linux-gnu-gcc -E -P -include $ROOT/tfa/plat/msoc/include/msoc_boot0.h - | tail -1)
back="ldr x0, =$DONE; smc #0; b ."
signed_block bl2 "$back"
run $W/b.img > $W/out
check "bl2: signed test block that only comes back" $W/out "EPBL: BL2 returned by SMC from non-secure EL1" "ERROR"
signed_block bl2 'b .'
run $W/b.img > $W/out
check "bl2: signed block that does not come back" $W/out "EPBL: Booting BL2" "SB: el3_mon:"
signed_block bl2 'mov x0, #0; smc #0; b .'
run $W/b.img > $W/out
check "bl2: signed block that comes back with another SMC" $W/out "EPBL: BL2 came back with SMC 0x0" "SB: el3_mon:"
signed_block bl2 "mov x1, #0x02020000; ldr x0, [x1]; $back"
run $W/b.img > $W/out
check "bl2: signed block that reads secure RAM before it comes back" $W/out "EPBL: Booting BL2" "EPBL: BL2 returned"
signed_block bl2 "mrs x0, s3_0_c2_c1_0; $back"
run $W/b.img > $W/out
check "bl2: signed block that takes another exception to EL3" $W/out "EPBL: exception while BL2 ran" "EPBL: BL2 returned"

# firmware of the always-on sub-systems: EPBL checks each slot before it copies the image
# to the sub-system's SRAM and stops when the released core shows no sign of its firmware
for s in esca_phy0 esca_app; do
  flip $MS/boot0.img $W/b.img $(( $(slot_off $s) + 0x200 ))
  run $W/b.img > $W/out
  check "$s: image byte changed" $W/out "SB: $s: signature verification failed" "EPBL: $s: firmware"
  # a vector table whose every entry is a loop (Thumb "b ." at 0x100): the core runs, no
  # firmware shows up
  python3 -c 'import struct, sys
img = struct.pack("<48I", 0x1000, *[0x101] * 47).ljust(0x100, b"\0") + bytes.fromhex("fee7") * 2
open(sys.argv[1], "wb").write(img)' $W/blk.bin
  $IMG sign --key $VALID_KEY --in $W/blk.bin --out $W/blk.slot --slot $s > /dev/null
  boot0_with $W/b.img $s $W/blk.slot
  run $W/b.img > $W/out
  check "$s: signed image that is no firmware" $W/out "EPBL: $s: the firmware did not start" "SB: el3_mon:"
done

# the secure-world slots of the configuration: one byte changed in each
for s in $SEC_SLOTS; do
  flip $MS/boot0.img $W/b.img $(( $(slot_off $s) + 0x40 ))
  run $W/b.img > $W/out
  check "$s: image byte changed" $W/out "SB: $s: signature verification failed" "EL3_Monitor: v"
done

# sign type field set to the other algorithm's number
other_type=$([ "$MSOC_SIGN_ALG" = "ecdsa-p384" ] && echo 1 || echo 3)
set_word $MS/boot0.img $W/b.img $(( $(slot_off bootloader) + $(slot_size bootloader) - 524 )) $other_type
run $W/b.img > $W/out
check "bootloader: sign type of another algorithm" $W/out "SB: bootloader: sign type $other_type, this boot chain takes type" "welcome to lk"

# rollback count field changed (it is covered by the signature)
flip $MS/boot0.img $W/b.img $(( $(slot_off bootloader) + $(slot_size bootloader) - 528 ))
run $W/b.img > $W/out
check "bootloader: rollback count changed" $W/out "SB: bootloader: signature verification failed" "welcome to lk"

# signature byte changed
flip $MS/boot0.img $W/b.img $(( $(slot_off el3_mon) + $(slot_size el3_mon) - 100 ))
run $W/b.img > $W/out
check "el3_mon: signature byte changed" $W/out "SB: el3_mon: signature verification failed" "EL3_Monitor: v"

# bootloader signed with another key
$IMG keygen --key $W/other.pem --alg $MSOC_SIGN_ALG > /dev/null
$IMG sign --key $W/other.pem --in ${LK_OUT:-$ROOT/build/lk-msoc}/build-msoc-arm64-android/lk.bin \
     --out $W/bl.slot --slot bootloader > /dev/null
boot0_with $W/b.img bootloader $W/bl.slot
run $W/b.img > $W/out
check "bootloader: signed with another key" $W/out "SB: bootloader: signature verification failed" "welcome to lk"

# image older than the boot ROM allows: a ROM built with a minimum rollback count of 1
# meets the fwbl1 slot, the first one it checks, which is signed with count 0
make -C $ROOT/src/tfa -j"$(nproc)" CROSS_COMPILE=aarch64-linux-gnu- PLAT=msoc \
  BUILD_BASE=$ROOT/build/tfa-minrp-$MSOC_SIGN_ALG MSOC_SIGN_ALG=$MSOC_SIGN_ALG \
  MSOC_MBEDTLS_DIR=$ROOT/src/mbedtls MSOC_AVB_DIR=$ROOT/src/avb \
  MSOC_KEY_DIR=$ROOT/build/msoc/keys/$MSOC_SIGN_ALG \
  MSOC_GIC_VERSION=$GICV BL2_RUNS_AT_EL3=1 MSOC_SB_MIN_RP_COUNT=1 bl1 > $W/minrp_build.log 2>&1 || { echo "FAIL  ROM build with a minimum rollback count"; tail -5 $W/minrp_build.log; fail=1; }
ROM=$ROOT/build/tfa-minrp-$MSOC_SIGN_ALG/msoc/release/bl1.bin run $MS/boot0.img > $W/out
check "fwbl1: rollback count below the ROM's minimum" $W/out "SB: fwbl1: rollback count 0 is below the minimum 1" "EPBL: v"

[ $fail = 0 ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $fail
