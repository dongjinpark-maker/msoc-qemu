#!/bin/bash
# S1: boot the prebuilt Cuttlefish arm64 Android image on QEMU (TCG) via cvd.
# Usage: scripts/s1_launch.sh [extra cvd create flags...]
# Runs under nested `sg` so that kvm/cvdnetwork/render group membership is active
# even in shells that were started before the groups were added.
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
CF=$ROOT/cf/arm64
EXTRA="$*"
# Refuse to start a second device: each one takes 4 GB of RAM and this host has 15 GB.
if cvd fleet 2>/dev/null | grep -q '"group_name"'; then
  echo "A Cuttlefish device already exists (see: cvd fleet). Run scripts/s1_stop.sh first." >&2
  exit 1
fi
# Modules loaded at boot: the vendor_boot and vbmeta of scripts/vendor_boot_build.sh replace the
# stock ones when they exist and the firmware is the one they need (AUTOLOAD_NEEDS in
# build/android/autoload.conf against build/msoc/machine.conf). With another firmware the
# stock images are used: a boot-list module that fails to load stops first-stage init.
# A set that is incomplete, or older than what it was made from (modules, module.conf, the
# stock images, the build script), is refused. scripts/vendor_boot_build.sh --check decides.
#   MSOC_AUTOLOAD=0 scripts/s1_launch.sh    stock images whatever is built
AB=${MSOC_ANDROID_OUT:-$ROOT/build/android}
PRODUCT=$CF
BOOTCONFIG=""     # what Android gets on top of Cuttlefish's androidboot values
AUTOLOAD_FMP_KEYS=""
AUTOLOAD_KO=""
if [ "${MSOC_AUTOLOAD:-1}" != "0" ] && [ -e $AB ]; then
  why=$($ROOT/scripts/vendor_boot_build.sh --check); rc=$?
  case $rc in
    0) PRODUCT=$AB/product     # cf/arm64 as links, with the two images replaced
       . $AB/autoload.conf
       echo "vendor_boot: $AB (loads at boot: $AUTOLOAD_KO)" >&2 ;;
    2) echo "vendor_boot: stock, $AB is not used ($why)" >&2 ;;
    *) echo "$AB is out of date or incomplete (see above)." >&2
       echo "Run scripts/vendor_boot_build.sh, or launch with MSOC_AUTOLOAD=0 for the stock image." >&2
       exit 1 ;;
  esac
else
  echo "vendor_boot: stock" >&2
fi
# KeyMint and Gatekeeper in Trusty: the set of scripts/trusty_hals_build.sh (odm with the
# HALs that talk to Trusty, in a super image and a vbmeta of its own) on top of the set
# above, when both exist and that set loads the Trusty driver (the check above has then
# found the firmware to be Trusty under Hafnium). In the configuration "tee" Cuttlefish is
# told to select its host-backed HAL packages and the services of the new odm run in their
# place (android/odm-trusty/init.msoc_trusty.rc); in "vm" (the security VM) no package is
# selected and the new odm and system_ext declare and run the services.
#   MSOC_TRUSTY_HALS=0 scripts/s1_launch.sh    KeyMint and Gatekeeper as Cuttlefish has them
TH=${MSOC_TRUSTY_HALS_OUT:-$ROOT/build/android-trusty}
if [ "${MSOC_TRUSTY_HALS:-1}" != "0" ] && [ "$PRODUCT" = "$AB/product" ] && [ -e $TH ]; then
  case " $AUTOLOAD_KO " in *" trusty-ipc.ko "*) drv=1 ;; *) drv=0 ;; esac
  if [ $drv = 0 ]; then
    echo "KeyMint, Gatekeeper: as in the stock image ($AB does not load the Trusty driver)" >&2
  else
    cfg=$($ROOT/scripts/trusty_hals_build.sh --check) || {
      echo "$TH is out of date or incomplete: $cfg" >&2
      echo "Run scripts/trusty_hals_build.sh [tee|vm], or launch with MSOC_TRUSTY_HALS=0." >&2
      exit 1; }
    PRODUCT=$TH/product
    EXTRA="$EXTRA --secure_hals=oemlock,host_keymint_secure,host_gatekeeper_secure"
    if [ "$cfg" = vm ]; then
      # the security VM serves KeyMint and Gatekeeper; no package of Cuttlefish declares them
      # (bootconfig ro.boot.vendor.apex.*, ":=" replaces what Cuttlefish sets)
      BOOTCONFIG="$BOOTCONFIG androidboot.vendor.apex.com.android.hardware.keymint:=none androidboot.vendor.apex.com.android.hardware.gatekeeper:=none"
      echo "KeyMint, Gatekeeper: in the security VM ($TH)" >&2
    else
      echo "KeyMint, Gatekeeper: in Trusty ($TH)" >&2
    fi
  fi
else
  echo "KeyMint, Gatekeeper: as in the stock image" >&2
fi
# Keys of /data. The UFS driver as built by default takes hardware-wrapped keys only, and an
# fstab of its own asks vold for them (scripts/fstab_ufs.sh; it is in the two sets above). Not
# on virtio-blk, not with a driver built for raw keys, not on a UFS device without key slots.
STORAGE=$(. $ROOT/scripts/qemu-wrap/config.sh; echo "${STORAGE_SELECT:-virtio} ${UFS_OPTS:-}")
case "$STORAGE $AUTOLOAD_KO " in
  ufs*" ufs-exynos-core.ko "*|virtio*) ;;
  *) echo "The disks are on UFS (STORAGE_SELECT in scripts/qemu-wrap/config.sh), and the vendor_boot" >&2
     echo "chosen above has no driver for it: Android would not find them. Use the set of" >&2
     echo "scripts/vendor_boot_build.sh with the firmware it needs, or STORAGE_SELECT=virtio." >&2
     exit 1 ;;
esac
case "$STORAGE" in
  ufs*crypto-slots=0*) echo "keys of /data: raw, no inline encryption (UFS_OPTS)" >&2 ;;
  ufs*)
    if [ "$AUTOLOAD_FMP_KEYS" != wrapped ]; then
      echo "keys of /data: raw" >&2
    elif [ "$PRODUCT" = "$TH/product" ]; then
      BOOTCONFIG="$BOOTCONFIG androidboot.fstab_suffix:=msoc.ufs"
      echo "keys of /data: hardware-wrapped" >&2
    else
      echo "The UFS driver of $AB takes hardware-wrapped keys only; the fstab for them is in $TH," >&2
      echo "which is not used. Run scripts/trusty_hals_build.sh, or build the driver for raw keys" >&2
      echo "(MSOC_FMP_KEYS=raw scripts/ko_build.sh ufs_exynos, scripts/vendor_boot_build.sh)." >&2
      exit 1
    fi ;;
esac
# base64 because the command goes through three shells
[ -z "$BOOTCONFIG" ] || EXTRA="$EXTRA --extra_bootconfig_args_base64=$(printf '%s' "${BOOTCONFIG# }" | base64 -w0)"
# Number of CPUs: what the msoc firmware was built for (build/msoc/machine.conf, written by
# scripts/tfa_build.sh msoc); 4 for the other machines.
CPUS=4
if [ "$(. $ROOT/scripts/qemu-wrap/config.sh; echo "${MACHINE_SELECT:-virt}")" = "msoc" ] && [ -f $ROOT/build/msoc/machine.conf ]; then
  CPUS=$(. $ROOT/build/msoc/machine.conf; echo "${MSOC_CPUS:-4}")
fi
CMD="cvd create --host_path=$CF --product_path=$PRODUCT --vm_manager=qemu_cli \
  --qemu_binary_dir=$ROOT/scripts/qemu-wrap --cpus=$CPUS --memory_mb=4096 \
  --report_anonymous_usage_stats=n $EXTRA"
exec sg kvm -c "sg cvdnetwork -c \"sg render -c '$CMD'\""
