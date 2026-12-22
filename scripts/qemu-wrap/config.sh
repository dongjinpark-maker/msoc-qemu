# Settings read by scripts/qemu-wrap/qemu-system-aarch64 on every QEMU start.
#   bundled = QEMU 10.2.90 from the Cuttlefish host package (S1 baseline)
#   built   = build/qemu/qemu-system-aarch64, built from src/qemu (S3a)
QEMU_SELECT=built
# Bootloader:
#   uboot = the U-Boot that Cuttlefish ships (S1 baseline)
#   lk    = build/lk/build-qemu-virt-arm64-android/lk.elf, built by scripts/lk_build.sh (S3c)
#   tfa   = build/tfa/flash.bin, built by scripts/tfa_build.sh: TF-A at EL3, LK as BL33 (S3d)
BOOTLOADER_SELECT=tfa
# Machine type:
#   virt = QEMU's virt machine, as Cuttlefish asks for
#   msoc = the project's machine (machine/hw/arm/msoc.c): SoC-style memory map, boot ROM
#          build/msoc/rom.bin and signed boot storage build/msoc/boot0.img
#          (scripts/tfa_build.sh msoc). Needs QEMU_SELECT=built. (S3e, S3f)
#          GIC version, CPU options and secure OS are fixed when the firmware is built
#          (MSOC_GIC_VERSION, MSOC_SECURE_OS for tfa_build.sh; result in build/msoc/machine.conf).
MACHINE_SELECT=msoc
# Storage (msoc only):
#   ufs    = the disks are units of the machine's UFS device (S26 host driver in the kernel)
#   virtio = virtio-blk disks, as Cuttlefish asks for
STORAGE_SELECT=ufs
# Where the boot ROM and EPBL read the signed images from (STORAGE_SELECT=ufs only):
#   ufs   = the boot units A and B of the UFS device
#   flash = the second flash, as with virtio disks
BOOT_STORAGE_SELECT=ufs
# Properties of the UFS controller for a comparison, e.g. "crypto-slots=0" (no FMP: the CPU
# encrypts /data, in the same format). Read again before every QEMU start. Empty (default) = none.
UFS_OPTS=
# Sensor data gate (scripts/sensors_gate.py): 1 = on (default), 0 = QEMU reads Cuttlefish's
# sensor FIFOs directly, as before 2026-12-11.
SENSORS_GATE=1

# Guest RAM:
#   memfd = shared anonymous memory (memory-backend-memfd): never written to the host disk
#   file  = the file in the instance directory that Cuttlefish asks for (S1 baseline)
QEMU_RAM=memfd
# Profiling: 1 = start QEMU under scripts/qprof (build/qprof/qprof.so); samples go to
# build/qprof/dev.<pid>.<n> at every QEMU exit. 0 = off (default). Read again before every
# QEMU start: change it and reboot the guest.
QEMU_PROFILE=0
# RPMB device for Trusty's secure storage (msoc): 1 = the mock program rpmb_dev of the Trusty
# build, behind a virtio serial port (default); 0 = none.
RPMB_MOCK=1
# Number of CPUs for a comparison: QEMU is started with this many instead of the device's
# own number (cvd create --cpus, from the firmware's machine.conf). Read again before every
# QEMU start. Empty (default) = the device's number.
QEMU_SMP=
# gdb stub: a port number = QEMU listens for a debugger on 127.0.0.1:<port> (scripts/cpu_pcs.py).
# Empty (default) = no stub. Read again before every QEMU start.
QEMU_GDB=
# TCG plugin: <file>[,<argument>...] = QEMU loads it, messages in logs/qemu_plugin.log
# (scripts/rtrace/rtrace.c, the exception level trace; its arguments there). Empty (default) = none.
# Read again before every QEMU start. $ROOT is the repository.
QEMU_PLUGIN=

# Optional: replace the value Cuttlefish passes to -cpu, e.g. "max,pauth=off"
#QEMU_CPU_OVERRIDE=
