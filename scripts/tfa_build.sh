#!/bin/bash
# Build the EL3 boot chain: TF-A BL1/BL2/BL31 with LK as BL33.
#
# Usage: scripts/tfa_build.sh [qemu|msoc]
#
#   qemu (default)  QEMU "virt" machine (S3d)  -> build/tfa/flash.bin
#        image of the boot flash at 0x0:  0x00000 bl1.bin,  0x40000 fip.bin (BL2, BL31, LK)
#        run: -machine virt,secure=on -bios build/tfa/flash.bin
#
#   msoc            the project's machine (S3e, S3f)  -> build/msoc/rom.bin, build/msoc/boot0.img
#        rom.bin    boot ROM (flash0, 0x0): TF-A BL1 with the root public key  = iROM
#        boot0.img  boot storage (flash1): signed images in fixed slots
#                   (tfa/plat/msoc/include/msoc_boot0.h, scripts/msoc_image.py):
#                   fwbl1 = BL1 (4 KiB, jumps to EPBL: tfa/plat/msoc/stage_stub.S),
#                   epbl = EPBL (TF-A BL2 built for EL3: loads and checks what follows),
#                   bl2 = BL2 (4 KiB, run by EPBL at non-secure EL1, returns by SMC:
#                   tfa/plat/msoc/bl2_dummy.S),
#                   esca_phy0, esca_app = firmware of the always-on sub-systems APM0 and
#                   ASM (subsys/esca, built here by scripts/esca_fw_build.sh), which EPBL
#                   copies to their SRAM and starts,
#                   el3_mon = TF-A BL31 (EL3_Monitor), bootloader = LK
#        The stages are named after the Exynos chain, also on the console.
#        Table: architecture.md section 1.
#        The signing key is created on first use in build/msoc/keys/ (a development key; it
#        is not in git). Options: MSOC_GIC_VERSION, MSOC_SECURE_OS (see below).
#        run: -machine msoc -bios build/msoc/rom.bin
#             -drive if=pflash,unit=1,format=raw,readonly=on,file=build/msoc/boot0.img
#
# LK is built for the address TF-A loads BL33 at (DRAM + 0x20000000). On virt there is no
# EL2 unless the machine is started with virtualization=on; msoc has EL2 and the kernel starts
# there. The msoc platform lives in this repository (tfa/plat/msoc) and is linked
# into src/tfa/plat by scripts/src_fetch.sh.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
# A running device reads the outputs at every reboot. To build next to it, give other
# directories: TFA_OUT (TF-A objects), LK_OUT (LK build root), MSOC_OUT (rom.bin, boot0.img).
OUT=${TFA_OUT:-$ROOT/build/tfa}
PLAT=${1:-qemu}
case "$PLAT" in
  qemu) LK_PROJECT=qemu-virt-arm64-android; LK_BL33_ROOT=${LK_OUT:-$ROOT/build/lk-bl33} ;;
  msoc) LK_PROJECT=msoc-arm64-android;      LK_BL33_ROOT=${LK_OUT:-$ROOT/build/lk-msoc} ;;
  *) echo "unknown platform: $PLAT" >&2; exit 1 ;;
esac
LK_BIN=$LK_BL33_ROOT/build-$LK_PROJECT/lk.bin

# LK linked where the TF-A platform loads BL33 (NS_IMAGE_OFFSET = DRAM + 0x20000000).
# With Trusty as the secure partition the bootloader adds the device tree nodes of Trusty's
# Linux driver; it cannot find that out at run time without an FF-A call, which it must not
# make, so it is told here.
LK_DEFS=
[ "${MSOC_SECURE_OS:-none}" = hafnium ] && [ "${MSOC_SP:-testsp}" = trusty ] && LK_DEFS="MSOC_TRUSTY_FFA=1"
LK_BUILDROOT=$LK_BL33_ROOT LK_LOAD_OFFSET=0x20000000 LK_EXTRA_DEFINES=$LK_DEFS $ROOT/scripts/lk_build.sh $LK_PROJECT

# CPU features that lower exception levels may use only if EL3 allows it. Cuttlefish runs
# QEMU with "-cpu max", which has more of them than TF-A's QEMU platform switches on; the
# kernel then takes an undefined instruction on its first use (seen with FPMR). The value 2
# means "enable if the CPU has it".
FEATURES="ENABLE_FEAT_FPMR=2 ENABLE_FEAT_MTE2=2 ENABLE_SME2_FOR_NS=2 ENABLE_FEAT_THE=2 \
  ENABLE_FEAT_D128=2 ENABLE_FEAT_AIE=2 ENABLE_FEAT_FGT2=2 ENABLE_FEAT_LS64_ACCDATA=2 \
  ENABLE_FEAT_PFAR=2 ENABLE_FEAT_DEBUGV8P9=2 ENABLE_FEAT_EBEP=2 ENABLE_FEAT_CSV2_3=2 \
  ENABLE_FEAT_MPAM=2"

if [ "$PLAT" = "qemu" ]; then
  make -C $ROOT/src/tfa -j"$(nproc)" CROSS_COMPILE=aarch64-linux-gnu- PLAT=qemu BUILD_BASE=$OUT \
    BL33=$LK_BIN $FEATURES all fip

  REL=$OUT/qemu/release
  FLASH=$OUT/flash.bin
  rm -f $FLASH.new
  dd if=$REL/bl1.bin of=$FLASH.new bs=4096 conv=notrunc status=none
  dd if=$REL/fip.bin of=$FLASH.new bs=4096 seek=64 conv=notrunc status=none
  mv $FLASH.new $FLASH      # replace in one step: a running device reads this file at every reboot
  ls -la $REL/bl1.bin $REL/bl2.bin $REL/bl31.bin $REL/fip.bin $FLASH
  exit 0
fi

# msoc: BL1 becomes the boot ROM (iROM); the two stub stages, BL2, LK, BL31 (EL3_Monitor)
# and the secure OS are signed and placed in the boot storage.
#   MSOC_GIC_VERSION   GIC the firmware is built for: 3. The machine follows the Exynos 2600
#                      since 2026-12-20 and has a GICv3 only (the GIC-400 variant is gone)
#   MSOC_SECURE_OS     none (default)
#                      trusty:  BL31 gets the Trusty dispatcher and the image built by
#                               scripts/trusty_build.sh goes into the tzsw slot (BL32, S-EL1)
#                      hafnium: BL31 gets the SPMD; Hafnium (S-EL2) is BL32 in the spmc slot
#                               and its secure partition is in the tzsw slot
#   MSOC_SP            the secure partition under Hafnium:
#                      testsp (default): the project's test partition (secure/testsp)
#                      trusty:           Trusty built for Hafnium (trusty/project), with
#                                        execution contexts for all CPUs; the normal world
#                                        reaches it with FF-A direct requests and FFA_RUN
MS=${MSOC_OUT:-$ROOT/build/msoc}
IMG=$ROOT/scripts/msoc_image.py
# signature algorithm of the boot chain: ecdsa-p384 (default) or rsa4096. Each has its own
# development root key and generated header under build/msoc/keys.
# MSOC_P384_IMPL=mbedtls builds the P-384 check from Mbed TLS instead of
# tfa/plat/msoc/msoc_p384.c (the default; tfa/plat/msoc/platform.mk).
SIGN_ALG=${MSOC_SIGN_ALG:-ecdsa-p384}
KEYS=$ROOT/build/msoc/keys/$SIGN_ALG
KEY=$KEYS/root0.pem
GICV=${MSOC_GIC_VERSION:-3}
SECURE_OS=${MSOC_SECURE_OS:-none}
# number of CPUs the machine is run with (scripts/s1_launch.sh and the test scripts read it
# from machine.conf). The Hafnium manifests have nodes for eight (tos_fw_config.dts), and
# the GICv3 redistributor region of the machine has room for eight.
# MSOC_SECURE_OS=trusty stays at four: that Trusty image (project generic-arm64) numbers
# four CPUs to a cluster, the machine has all CPUs in one cluster, and CPUs 4 to 7 do not
# come back from Trusty when the kernel starts them.
MAX_CPUS=8
[ "$SECURE_OS" = trusty ] && MAX_CPUS=4
CPUS=${MSOC_CPUS:-$MAX_CPUS}
case "$CPUS" in [1-8]) ;; *) echo "MSOC_CPUS is 1 to 8" >&2; exit 1 ;; esac
[ "$CPUS" -le $MAX_CPUS ] || { echo "MSOC_CPUS: at most $MAX_CPUS with MSOC_SECURE_OS=$SECURE_OS" >&2; exit 1; }
mkdir -p $MS $KEYS
$IMG keygen --key $KEY --alg $SIGN_ALG
$IMG pubkey --key $KEY --header $KEYS/msoc_root_pubkey.h          # compiled into BL1 and BL2

SPD_ARGS=""
CPU_OPTS=""
case "$SECURE_OS" in
  none) ;;
  trusty)
    TRUSTY_BIN=${TRUSTY_BIN:-$ROOT/build/trusty/build-generic-arm64/lk.bin}
    [ -f "$TRUSTY_BIN" ] || { echo "no Trusty image ($TRUSTY_BIN): run scripts/trusty_build.sh" >&2; exit 1; }
    # - the generic services give Trusty its console and the GIC addresses through SMCs
    # - the dispatcher switches the FP registers between the worlds (CTX_INCLUDE_FPREGS).
    #   TF-A then keeps SVE for the normal world only if it switches the SVE state as well,
    #   and cannot offer SME at all: SME is taken out of the CPU model (CPU_OPTS).
    SPD_ARGS="SPD=trusty TRUSTY_SPD_WITH_GENERIC_SERVICES=1 CTX_INCLUDE_SVE_REGS=1 ENABLE_SVE_FOR_SWD=1 ENABLE_SME_FOR_NS=0 ENABLE_SME2_FOR_NS=0"
    FEATURES=${FEATURES/ENABLE_SME2_FOR_NS=2/}
    CPU_OPTS="sme=off" ;;
  hafnium)
    # SPMC at S-EL2 (Hafnium) with one secure partition. Hafnium is built from the Trusty
    # tree, together with the Trusty that runs under it:
    # "scripts/trusty_build.sh msoc-trusty-hafnium" (TRUSTY_OUT=$PWD/build/trusty-hafnium).
    HF_DIR=${HAFNIUM_DIR:-$ROOT/build/trusty-hafnium/build-msoc-trusty-hafnium}
    HAFNIUM_BIN=$HF_DIR/external/hafnium/hafnium.bin
    SP=${MSOC_SP:-testsp}
    mkdir -p $MS
    case "$SP" in
      testsp)
        # the test partition is small enough to build here
        MANIFESTS=$ROOT/secure/testsp
        SP_NAME=msoc-test; SP_PM=$MANIFESTS/testsp.dts; SP_BIN=$MS/testsp.bin
        SP_UUID=b9eedc68-1cd4-4df4-8ba1-7daf7303ef56
        aarch64-linux-gnu-gcc -nostdlib -ffreestanding -static -no-pie -fno-pic -O2 \
          -mgeneral-regs-only -mstrict-align -fno-stack-protector -Wall -Wextra -Werror \
          -Wl,-T,$MANIFESTS/testsp.ld -Wl,--build-id=none -Wl,--no-warn-rwx-segments \
          -o $MS/testsp.elf $MANIFESTS/entry.S $MANIFESTS/testsp.c
        aarch64-linux-gnu-objcopy -O binary $MS/testsp.elf $SP_BIN ;;
      trusty)
        MANIFESTS=$ROOT/trusty/project/msoc-hafnium
        SP_NAME=trusty; SP_PM=$MANIFESTS/trusty.dts; SP_BIN=$HF_DIR/lk.bin
        SP_UUID=40ee25f0-a2bc-304c-8c4c-a173c57d8af1 ;;
      *) echo "unknown MSOC_SP: $SP" >&2; exit 1 ;;
    esac
    for f in "$HAFNIUM_BIN" "$SP_BIN"; do
      [ -f "$f" ] || { echo "missing $f: run TRUSTY_OUT=$ROOT/build/trusty-hafnium scripts/trusty_build.sh msoc-trusty-hafnium" >&2; exit 1; }
    done
    # - the SPMD in BL31 hands the secure world to the SPMC and keeps the EL2 register
    #   context of both worlds (CTX_INCLUDE_EL2_REGS)
    # - the SPMC saves and restores the FP/SVE state of the normal world itself, so SVE must
    #   be usable in the secure world (ENABLE_SVE_FOR_SWD); SME stays out of the CPU model
    SPD_ARGS="SPD=spmd SPMD_SPM_AT_SEL2=1 CTX_INCLUDE_EL2_REGS=1 ENABLE_FEAT_SEL2=2 ENABLE_SVE_FOR_SWD=1"
    SPD_ARGS="$SPD_ARGS ENABLE_SME_FOR_NS=0 ENABLE_SME2_FOR_NS=0"
    SPD_ARGS="$SPD_ARGS QEMU_TOS_FW_CONFIG_DTS=$MANIFESTS/tos_fw_config.dts QEMU_TB_FW_CONFIG_DTS=$MANIFESTS/tb_fw_config.dts"
    # TF-A packs the secure partition (make target "sp"; package = [header][manifest][image]).
    # It wants the partitions in a layout file, from which tools/sptool/sp_mk_generator.py
    # writes the rules into <build>/sp_gen.mk. That generator needs Poetry and the Python
    # "fdt" package; for the one partition here the same rules are written below instead.
    SP_PM_OFFSET=0x1000; SP_IMG_OFFSET=0x4000    # image offset = entrypoint-offset of the manifest
    SP_DTB=$(basename ${SP_PM%.dts}).dtb
    cat > $MS/sp_layout.json <<LAYOUT
{
  "$SP_NAME": {
    "image": { "file": "$SP_BIN", "offset": "$SP_IMG_OFFSET" },
    "pm":    { "file": "$SP_PM", "offset": "$SP_PM_OFFSET" },
    "uuid":  "$SP_UUID",
    "owner": "Plat"
  }
}
LAYOUT
    SPD_ARGS="$SPD_ARGS SP_LAYOUT_FILE=$MS/sp_layout.json"
    FEATURES=${FEATURES/ENABLE_SME2_FOR_NS=2/}
    CPU_OPTS="sme=off" ;;
  *) echo "unknown MSOC_SECURE_OS: $SECURE_OS" >&2; exit 1 ;;
esac

# TF-A does not rebuild objects when only make options change: one directory per configuration
CFG=$OUT/msoc-gicv$GICV-$SECURE_OS-$SIGN_ALG${MSOC_P384_IMPL:+-$MSOC_P384_IMPL}
if [ "$SECURE_OS" = "hafnium" ]; then
  CFG=$CFG-$SP
  # after the layout file, so make finds sp_gen.mk up to date and does not run the generator
  mkdir -p $CFG/msoc/release
  printf '%s\n' \
    "# written by scripts/tfa_build.sh (see there); what sp_mk_generator.py would write" \
    "FDT_SOURCES += $SP_PM" \
    "SP_PKGS += \$(BUILD_PLAT)/sp.pkg" \
    "\$(BUILD_PLAT)/sp.pkg: \$(BUILD_PLAT)/fdts/$SP_DTB $SP_BIN" \
    "	\$(q)echo Generating \$@" \
    "	\$(q)\$(PYTHON) \$(SPTOOL) -i $SP_BIN:\$(BUILD_PLAT)/fdts/$SP_DTB --pm-offset $SP_PM_OFFSET --img-offset $SP_IMG_OFFSET -o \$@" \
    > $CFG/msoc/release/sp_gen.mk
fi
make -C $ROOT/src/tfa -j"$(nproc)" CROSS_COMPILE=aarch64-linux-gnu- PLAT=msoc BUILD_BASE=$CFG \
  MSOC_SIGN_ALG=$SIGN_ALG ${MSOC_P384_IMPL:+MSOC_P384_IMPL=$MSOC_P384_IMPL} \
  MSOC_MBEDTLS_DIR=$ROOT/src/mbedtls MSOC_AVB_DIR=$ROOT/src/avb \
  MSOC_KEY_DIR=$KEYS MSOC_GIC_VERSION=$GICV BL2_RUNS_AT_EL3=1 $SPD_ARGS \
  $FEATURES all $([ "$SECURE_OS" = "hafnium" ] && echo dtbs sp)

REL=$CFG/msoc/release

# BL1 and BL2, the two stages that are not TF-A images. BL1 (stage_stub.S) is linked for the
# address the boot ROM loads it to and jumps to the entry point of the EPBL just built
# (TF-A's BL2, at EL3: BL2_RUNS_AT_EL3 above). BL2 (bl2_dummy.S) is linked for the DRAM
# address EPBL loads it to. TF-A's own files keep their names: bl2.bin is EPBL.
boot0_def() { echo "$1" | aarch64-linux-gnu-gcc -E -P -include $ROOT/tfa/plat/msoc/include/msoc_boot0.h - | tail -1; }
FWBL1_BASE=$(boot0_def MSOC_FWBL1_BASE)
STAGE_BL2_BASE=$(boot0_def MSOC_BL2_BASE)
EPBL_ENTRY=0x$(aarch64-linux-gnu-nm $REL/bl2/bl2.elf | awk '$3 == "bl2_entrypoint" {print $1}')
[ ${#EPBL_ENTRY} -gt 2 ] || { echo "bl2_entrypoint not found in $REL/bl2/bl2.elf" >&2; exit 1; }
small_stage() {   # name, source, load address, extra compiler flags
  aarch64-linux-gnu-gcc -c $4 -o $REL/$1.o $ROOT/tfa/plat/msoc/$2
  aarch64-linux-gnu-ld -e _start -Ttext=$3 --build-id=none -o $REL/$1.elf $REL/$1.o
  aarch64-linux-gnu-objcopy -O binary $REL/$1.elf $REL/$1.bin
  echo "stage $1: at $3, entry 0x$(aarch64-linux-gnu-nm $REL/$1.elf | awk '$3 == "_start" {print $1}'), $(stat -c %s $REL/$1.bin) bytes ($4)"
}
small_stage fwbl1 stage_stub.S $FWBL1_BASE "-DSTUB_NEXT=$EPBL_ENTRY"
small_stage stage_bl2 bl2_dummy.S $STAGE_BL2_BASE "-I$ROOT/tfa/plat/msoc/include"
echo "epbl: TF-A BL2 at EL3, entry $EPBL_ENTRY, $(stat -c %s $REL/bl2.bin) bytes"

# firmware of the always-on sub-systems (subsys/esca), which EPBL loads and starts
ESCA_OUT=$MS/esca $ROOT/scripts/esca_fw_build.sh

SLOTS="fwbl1=$MS/fwbl1.slot epbl=$MS/epbl.slot bl2=$MS/bl2.slot esca_phy0=$MS/esca_phy0.slot esca_app=$MS/esca_app.slot bootloader=$MS/bootloader.slot el3_mon=$MS/el3_mon.slot"
$IMG sign --key $KEY --in $REL/fwbl1.bin --out $MS/fwbl1.slot     --slot fwbl1
$IMG sign --key $KEY --in $REL/bl2.bin  --out $MS/epbl.slot       --slot epbl
$IMG sign --key $KEY --in $REL/stage_bl2.bin --out $MS/bl2.slot   --slot bl2
$IMG sign --key $KEY --in $MS/esca/esca_phy0.bin --out $MS/esca_phy0.slot --slot esca_phy0
$IMG sign --key $KEY --in $MS/esca/esca_app.bin  --out $MS/esca_app.slot  --slot esca_app
$IMG sign --key $KEY --in $LK_BIN       --out $MS/bootloader.slot --slot bootloader
$IMG sign --key $KEY --in $REL/bl31.bin --out $MS/el3_mon.slot    --slot el3_mon
if [ "$SECURE_OS" = "trusty" ]; then
  $IMG sign --key $KEY --in $TRUSTY_BIN --out $MS/tzsw.slot --slot tzsw
  SLOTS="$SLOTS tzsw=$MS/tzsw.slot"
fi
if [ "$SECURE_OS" = "hafnium" ]; then
  $IMG sign --key $KEY --in $REL/sp.pkg      --out $MS/tzsw.slot --slot tzsw
  $IMG sign --key $KEY --in $HAFNIUM_BIN    --out $MS/spmc.slot --slot spmc
  $IMG sign --key $KEY --in $REL/fdts/tos_fw_config.dtb --out $MS/tos_fw_config.slot --slot tos_fw_config
  $IMG sign --key $KEY --in $REL/fdts/tb_fw_config.dtb  --out $MS/tb_fw_config.slot  --slot tb_fw_config
  SLOTS="$SLOTS tzsw=$MS/tzsw.slot spmc=$MS/spmc.slot tos_fw_config=$MS/tos_fw_config.slot tb_fw_config=$MS/tb_fw_config.slot"
fi
$IMG boot0 --out $MS/boot0.img $SLOTS
cp $REL/bl1.bin $MS/rom.bin.new && mv $MS/rom.bin.new $MS/rom.bin
# What the machine has to look like for this firmware. The QEMU wrapper and
# scripts/lk_run_standalone.sh read it, so that machine and firmware cannot disagree.
cat > $MS/machine.conf <<CONF
# written by scripts/tfa_build.sh: machine options this firmware was built for
MSOC_GIC_VERSION=$GICV
MSOC_CPU_OPTS=$CPU_OPTS
MSOC_CPUS=$CPUS
MSOC_SECURE_OS=$SECURE_OS${SP:+
MSOC_SP=$SP}
MSOC_SIGN_ALG=$SIGN_ALG
MSOC_ESCA=1
CONF
# the trusted app that makes the wrapping keys of FMP (trusty/app/fmp): modules/fmp_kw needs it
if [ "$SECURE_OS" = "hafnium" ] && grep -q com.android.trusty.fmp "$SP_BIN"; then
  echo "MSOC_FMP_TA=1" >> $MS/machine.conf
fi
cat $MS/machine.conf
ls -la $REL/bl1.bin $REL/bl2.bin $REL/bl31.bin $LK_BIN $MS/rom.bin $MS/boot0.img
