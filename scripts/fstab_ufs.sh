#!/bin/bash
# Android's fstab for a msoc device with its disks on UFS, made from the stock one.
#
# Usage: scripts/fstab_ufs.sh raw|wrapped < fstab.cf.f2fs.hctr2 > <new file>
#   both      one line more: vold's sdcard on UFS unit 2, next to the one on virtio-blk
#   wrapped   the keys of /data are hardware-wrapped (fileencryption and metadata_encryption
#             with "wrappedkey"): the UFS driver as it is built by default takes no other keys.
#             Without the ext4 line of /data, whose mount options have no "inlinecrypt" and so
#             cannot use such keys
# The file for wrapped keys has a name of its own, fstab.msoc.ufs, chosen by
# androidboot.fstab_suffix (scripts/s1_launch.sh). It has to be in the vendor ramdisk
# (scripts/vendor_boot_build.sh) and in /odm/etc (scripts/trusty_hals_build.sh): both call this.
set -euo pipefail
die() { echo "fstab_ufs.sh: $*" >&2; exit 1; }
KEYS=${1:-}
case $KEYS in raw|wrapped) ;; *) die "raw or wrapped?" ;; esac
in=$(cat)

sd='/devices/*/block/vdc auto auto defaults voldmanaged=sdcard1:auto,encryptable=userdata'
[ "$(grep -cxF "$sd" <<< "$in")" = 1 ] || die "no line for the sdcard this script knows"
out=$(awk -v old="$sd" -v new="/devices/platform/38100000.ufs/*:2/block/sd* ${sd#* }" \
  '{ print } $0 == old { print new }' <<< "$in")

if [ $KEYS = wrapped ]; then
  fe='fileencryption=aes-256-xts:aes-256-hctr2:inlinecrypt_optimized'
  [ "$(grep -cE "^/dev/block/by-name/userdata /data f2fs [^ ]*inlinecrypt[, ][^ ]* ?[^ ]*,$fe," <<< "$in")" = 1 ] \
    || die "no F2FS line for /data this script knows"
  [ "$(grep -c 'metadata_encryption=' <<< "$in")" = 0 ] || die "the stock fstab chooses the metadata encryption itself"
  out=$(sed -e '\#^/dev/block/by-name/userdata /data ext4 #d' \
            -e "\#^/dev/block/by-name/userdata /data f2fs #s#,$fe,#,metadata_encryption=aes-256-xts:wrappedkey,$fe+wrappedkey,#" <<< "$out")
  [ "$(grep -c 'wrappedkey' <<< "$out")" = 1 ] || die "the line for /data did not change as expected"
fi
printf '%s\n' "$out"
