#!/bin/bash
# Run the LK bootloader on the source-built QEMU without Cuttlefish, with copies of a device's
# two disks (build/dev, see plan.md). For bootloader work: LK is up in about a second and the
# console (LK, then the kernel's earlycon) is on stdout.
#
# Usage: scripts/lk_run_standalone.sh [seconds] [extra kernel/LK arguments...]
#        BOOT_CHAIN=tfa scripts/lk_run_standalone.sh [seconds]     (through TF-A at EL3)
#        BOOT_CHAIN=msoc scripts/lk_run_standalone.sh [seconds]    (msoc machine, TF-A at EL3)
# Environment:
#   LK_ELF=<path>              another LK build
#   BCB_COMMAND=<text>         write this into the misc partition first, as Android does before
#                              a reboot: bootonce-bootloader (stay in fastboot), boot-recovery,
#                              boot-fastboot
#   ANDROID_SET=<dir>          boot with the vendor_boot.img and vbmeta.img of this directory
#                              (a set of scripts/vendor_boot_build.sh) in place of the ones in
#                              the disk copy: modules of the project that load at boot can be
#                              tried here up to their messages in the kernel log
#   QEMU_BIN=<file>            QEMU binary (default build/qemu/qemu-system-aarch64)
#   MSOC_DIR=<dir>             with BOOT_CHAIN=msoc: directory of rom.bin and boot0.img (default build/msoc)
#   MSOC_BOOT0=<file>          with BOOT_CHAIN=msoc: boot storage image (default build/msoc/boot0.img)
#   STORAGE=ufs                with BOOT_CHAIN=msoc: the disks are UFS units 0 and 1 in place of
#                              virtio-blk (default virtio). The partition tables of build/dev
#                              are rewritten for the sector size (scripts/disk_sector_size.py)
#   BOOT_STORAGE=ufs           with STORAGE=ufs: the boot stages are read from the UFS boot units
#                              4 (A) and 5 (B) in place of the flash (default flash). MSOC_BOOT0
#                              is unit A, MSOC_BOOT0_B unit B (default: the same file)
#   MACHINE_OPTS=<options>     appended to -machine, e.g. virtualization=on
#   QEMU_EXTRA=<arguments>     more QEMU arguments, e.g. "-d int -D /tmp/int.log" for a trace
#   RESET_STAYS=1              keep QEMU running over a guest reset (default: QEMU exits)
#   FASTBOOT_FWD=<host port>   add the "ethernet" NIC on a user-mode network and forward the
#                              host port to the bootloader's fastboot: fastboot -s tcp:127.0.0.1:<port>
#   seconds: stop QEMU after this long (default 60)
# Only the bootloader and early kernel can be judged here: the Cuttlefish devices
# (consoles, network, GPU, vsock) are missing, so Android does not come up.
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
SECS=${1:-60}; shift || true
PROJECT=${LK_PROJECT:-qemu-virt-arm64-android}
DEV=$ROOT/build/dev
QEMU=${QEMU_BIN:-$ROOT/build/qemu/qemu-system-aarch64}
LK_ELF=${LK_ELF:-$ROOT/build/lk/build-$PROJECT/lk.elf}   # LK_ELF: try another build
STORAGE=${STORAGE:-virtio}
case "$STORAGE" in ufs) SECTOR=4096 ;; virtio) SECTOR=512 ;; *) echo "STORAGE is ufs or virtio" >&2; exit 1 ;; esac
$ROOT/scripts/disk_sector_size.py --sector $SECTOR $DEV/os_composite.img $DEV/persistent_composite.img > /dev/null || exit 1
# fresh overlays every run: the base images stay as they were copied
$ROOT/build/qemu/qemu-img create -q -f qcow2 -b os_composite.img -F raw $DEV/os_overlay.qcow2
$ROOT/build/qemu/qemu-img create -q -f qcow2 -b persistent_composite.img -F raw $DEV/persistent_overlay.qcow2
# QEMU exits at a guest reset unless RESET_STAYS=1 (then the machine resets and boots again)
NO_REBOOT=-no-reboot
[ "${RESET_STAYS:-0}" = "1" ] && NO_REBOOT=
if [ -n "${ANDROID_SET:-}" ]; then
  # vendor_boot_a and vbmeta_a of the OS disk: partitions 20 and 12, at these sectors
  $ROOT/build/qemu/qemu-io -f qcow2 -c "write -s $ANDROID_SET/vendor_boot.img $((33989672 * 512)) $(stat -c %s $ANDROID_SET/vendor_boot.img)" \
    -c "write -s $ANDROID_SET/vbmeta.img $((33988648 * 512)) $(stat -c %s $ANDROID_SET/vbmeta.img)" $DEV/os_overlay.qcow2 > /dev/null
fi
if [ -n "${BCB_COMMAND:-}" ]; then
  # misc is partition 7 of the OS disk, at sector 428072 (see plan.md)
  BCB=$(mktemp); printf '%s' "$BCB_COMMAND" > $BCB; truncate -s 32 $BCB
  $ROOT/build/qemu/qemu-io -f qcow2 -c "write -s $BCB $((428072 * 512)) 32" $DEV/os_overlay.qcow2 > /dev/null
  rm -f $BCB
fi
NET=()
if [ -n "${FASTBOOT_FWD:-}" ]; then
  # same subnet and guest address as Cuttlefish's ethernet bridge, so the bootloader's
  # address from the bootconfig (192.168.98.3) is reachable
  NET=(-netdev "user,id=eth,net=192.168.98.0/24,host=192.168.98.1,dns=192.168.98.2,dhcpstart=192.168.98.3,hostfwd=tcp:127.0.0.1:${FASTBOOT_FWD}-192.168.98.3:5554"
       -device virtio-net-pci-non-transitional,netdev=eth,mac=00:1a:11:e1:cf:00)
fi
if [ "${BOOT_CHAIN:-lk}" = "tfa" ]; then
  # EL3 chain: TF-A BL1 -> BL2 -> BL31 -> LK (BL33), built by scripts/tfa_build.sh.
  # QEMU accepts -append only together with -kernel, so no extra arguments in this mode and
  # the kernel's output stops when its real console takes over from earlycon.
  MACHINE=virt,gic-version=2,secure=on
  FW=(-bios $ROOT/build/tfa/flash.bin)
elif [ "${BOOT_CHAIN:-lk}" = "msoc" ]; then
  # the project's machine type: starts at EL3 in the boot ROM by itself (scripts/tfa_build.sh msoc)
  # boot ROM in flash0, signed images in the boot storage (flash1). MSOC_BOOT0 selects another
  # boot storage image, e.g. a tampered one. machine.conf (written by tfa_build.sh) says which
  # GIC version and CPU options the firmware was built for.
  MSOC_DIR=${MSOC_DIR:-$ROOT/build/msoc}
  . $MSOC_DIR/machine.conf
  MACHINE=msoc,gic-version=$MSOC_GIC_VERSION
  CPU=max${MSOC_CPU_OPTS:+,$MSOC_CPU_OPTS}
  SMP=${MSOC_CPUS:-4}
  BOOT0=${MSOC_BOOT0:-$MSOC_DIR/boot0.img}
  FW=(-bios $MSOC_DIR/rom.bin)
  if [ "${BOOT_STORAGE:-flash}" = "ufs" ]; then
    MACHINE=$MACHINE,boot-storage=ufs
    FW+=(-drive "if=none,id=boot0a,format=raw,readonly=on,file=$BOOT0"
         -device ufs-lu,bus=ufs-bus.0,lun=4,boot-lun-id=1,drive=boot0a
         -drive "if=none,id=boot0b,format=raw,readonly=on,file=${MSOC_BOOT0_B:-$BOOT0}"
         -device ufs-lu,bus=ufs-bus.0,lun=5,boot-lun-id=2,drive=boot0b)
  else
    FW+=(-drive "if=pflash,unit=1,format=raw,readonly=on,file=$BOOT0")
  fi
else
  MACHINE=virt,gic-version=2
  FW=(-kernel $LK_ELF -append "keep_bootcon $*")
fi
if [ "$STORAGE" = "ufs" ]; then
  MACHINE=$MACHINE,ufs=on
  DISK0=ufs-lu,bus=ufs-bus.0,lun=0 DISK1=ufs-lu,bus=ufs-bus.0,lun=1
else
  DISK0=virtio-blk-pci-non-transitional DISK1=virtio-blk-pci-non-transitional
fi
exec timeout "$SECS" $QEMU -machine $MACHINE${MACHINE_OPTS:+,$MACHINE_OPTS} -cpu ${CPU:-max} -smp ${SMP:-4} -m 4096 \
  -nographic -monitor none ${NO_REBOOT} ${QEMU_EXTRA:-} \
  "${FW[@]}" "${NET[@]}" \
  -drive file=$DEV/os_overlay.qcow2,if=none,id=d0 -device $DISK0,drive=d0 \
  -drive file=$DEV/persistent_overlay.qcow2,if=none,id=d1 -device $DISK1,drive=d1 \
  < /dev/null
