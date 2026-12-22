#!/bin/bash
# Android images for KeyMint and Gatekeeper in Trusty: in the TEE, or in the security VM.
#
# The stock Cuttlefish image runs KeyMint and Gatekeeper as software in the normal world.
# This script makes the set of images with which Android uses the trusted apps in Trusty, in
# one of two configurations:
#
# tee  KeyMint and Gatekeeper in the TEE (Trusty under Hafnium), reached over the Trusty driver
#   odm       the stock odm partition (as ext4) plus
#               /odm/bin/hw/android.hardware.security.keymint-service.trusty_tee
#               /odm/bin/hw/android.hardware.gatekeeper-service.trusty
#               /odm/bin/storageproxyd
#               /odm/etc/init/init.msoc_trusty.rc, /odm/etc/ueventd.rc,
#               /odm/etc/selinux/odm_file_contexts            (android/odm-trusty)
#             The three programs are of the Android 17 release, built without an Android
#             build: the KeyMint HAL (KeyMint interface V5) by scripts/keymint_hal_build.sh,
#             the Gatekeeper HAL and storageproxyd by scripts/gatekeeper_storage_build.sh.
#             The interface declarations come from Cuttlefish's host-backed HAL packages, which
#             scripts/s1_launch.sh selects (their services are replaced, see the init file).
#
# vm   KeyMint and Gatekeeper in the security VM: Trusty as a protected VM under pKVM, which
#      reaches the TEE for secure storage and hwcrypto (reports/pkvm_security_vm.md)
#   odm       the stock odm plus storageproxyd (the TEE's storage still needs it), the TEE's
#             hwcrypto HAL (scripts/hwcrypto_hal_build.sh: the shared secret of the auth tokens),
#             /odm/etc/init/init.msoc_security_vm.rc, /odm/etc/ueventd.rc,
#             /odm/etc/selinux/odm_file_contexts            (android/odm-security-vm),
#             the interface declarations of the VM's services (accessor entries) and the
#             KeyMint feature file, as Android 17's KeyMint and Gatekeeper packages for the
#             security VM have them, and the device's policy precompiled again from the changed system_ext policy, with its
#             hashes (step 2b; build/secilc/secilc of scripts/secilc_build.sh)
#   system_ext  the stock system_ext (as ext4) plus what Android 17 installs for the security VM
#             (packages/modules/Virtualization/guest/trusty/security_vm/security_vm.mk):
#               /system_ext/bin/trusty_security_vm_launcher
#               /system_ext/bin/hw/android.hardware.security.keymint-service.trusty_system_vm
#               /system_ext/etc/init/ for both, /system_ext/etc/avf/{early_vms.xml,vm_profiles.json},
#               /system_ext/etc/vm/trusty_vm/{trusty_security_vm.elf, security_vm_instance_id,
#                 security_vm_rpc_services-base.json}
#             and the policy rules of Android 17's reference device that Cuttlefish's
#             policy lacks, with the property the KeyMint HAL sets when the VM is ready (step 2b). The two programs: scripts/security_vm_android_build.sh; the payload and the
#             instance ID: scripts/trusty_vm_build.sh security. The stock policy has their
#             domains and labels.
#   vbmeta_system  the stock one with the hashtree of the new system_ext, signed with the same
#             test key (the chain descriptor in vbmeta holds only that key)
#   scripts/s1_launch.sh selects no KeyMint and Gatekeeper package for this set
#   (androidboot.vendor.apex...:=none).
#
# Both:
#   odm       the rules storageproxyd needs for RPMB on UFS (android/odm-trusty/storageproxyd.cil)
#             in the odm policy, and the precompiled policy made again from it (step 2b)
#   super     the stock super.img with odm_a (and system_ext_a) replaced
#   vbmeta    the vbmeta of scripts/vendor_boot_build.sh with the hashtree of the new odm
#
# Usage: scripts/trusty_hals_build.sh [tee|vm]   build into build/android-trusty (default: tee)
#        scripts/trusty_hals_build.sh --check    is build/android-trusty complete and made
#                                                from what is there now? (exit 0 yes, 1 no,
#                                                2 it does not exist); prints the configuration
# scripts/s1_launch.sh uses the set when --check passes. Run scripts/vendor_boot_build.sh
# first: the Trusty driver has to be loaded at boot, and the vbmeta is made from its vbmeta.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
CF=$ROOT/cf/arm64
AB=${MSOC_ANDROID_OUT:-$ROOT/build/android}
OUT=${MSOC_TRUSTY_HALS_OUT:-$ROOT/build/android-trusty}
TT=$ROOT/src/trusty
KMHAL=$ROOT/build/keymint-hal/android.hardware.security.keymint-service.trusty_tee
SKHAL=$ROOT/build/keymint-hal/android.hardware.security.secretkeeper.trusty   # same script
GKHAL=$ROOT/build/gatekeeper-storage/android.hardware.gatekeeper-service.trusty
SPD=$ROOT/build/gatekeeper-storage/storageproxyd
SVM=$ROOT/build/security-vm-android
LAUNCHER=$SVM/trusty_security_vm_launcher
VMKMHAL=$SVM/android.hardware.security.keymint-service.trusty_system_vm
HWCRYPTO=$ROOT/build/hwcrypto-hal/android.hardware.trusty.hwcryptohal-service
PAYLOAD=$ROOT/build/trusty-vm/out/security
SECILC=$ROOT/build/secilc/secilc   # scripts/secilc_build.sh
VIRT=$TT/packages/modules/Virtualization/guest/trusty
KEY=$ROOT/src/avb/test/data/testkey_rsa4096.pem
SYS_GROUP=google_system_dynamic_partitions_a
GROUP=google_vendor_dynamic_partitions_a
ODM_SIZE=$((8 * 1024 * 1024))          # the new odm partition, with the hashtree
ODM_FS_SIZE=$((7 * 1024 * 1024))
die() { echo "$*" >&2; exit 1; }

# what the set is made from: small files by content, the stock super image by size and time
inputs() {   # <configuration>
  echo "configuration $1"
  ( cd $ROOT && sha256sum scripts/trusty_hals_build.sh android/odm-trusty/* android/secretkeeper/* \
      ${AB#$ROOT/}/vbmeta.img ${KEY#$ROOT/} )
  stat -c '%s %Y %n' $CF/super.img
  sha256sum $SPD $SKHAL $SECILC
  if [ "$1" = tee ]; then
    sha256sum $KMHAL $GKHAL
  else
    ( cd $ROOT && sha256sum android/odm-security-vm/* )
    sha256sum $LAUNCHER $VMKMHAL $HWCRYPTO $PAYLOAD/trusty_security_vm.elf $PAYLOAD/security_vm_instance_id \
      $CF/vbmeta_system.img
  fi
}

if [ "${1:-}" = "--check" ]; then
  [ -e $OUT ] || { echo "$OUT does not exist"; exit 2; }
  [ -e $OUT/inputs.txt ] || { echo "$OUT/inputs.txt is missing"; exit 1; }
  cfg=$(awk '/^configuration / {print $2}' $OUT/inputs.txt)
  [ -n "$cfg" ] || cfg=tee
  files="super.img vbmeta.img odm.img product/super.img product/vbmeta.img"
  [ "$cfg" = vm ] && files="$files system_ext.img vbmeta_system.img product/vbmeta_system.img"
  for f in $files; do
    [ -e $OUT/$f ] || { echo "$OUT/$f is missing"; exit 1; }
  done
  [ -e $AB/vbmeta.img ] || { echo "$AB/vbmeta.img is missing (scripts/vendor_boot_build.sh)"; exit 1; }
  [ "$(inputs $cfg 2>/dev/null)" = "$(cat $OUT/inputs.txt)" ] \
    || { echo "$OUT is older than what it is made from"; exit 1; }
  echo "$cfg"
  exit 0
fi
CFG=${1:-tee}
case $CFG in tee|vm) ;; *) die "usage: $0 [tee|vm] | --check" ;; esac
[ $# -le 1 ] || die "usage: $0 [tee|vm] | --check"
need="$CF/super.img $SPD $SKHAL $KEY $AB/vbmeta.img"
if [ $CFG = tee ]; then
  SRC=$ROOT/android/odm-trusty
  need="$need $KMHAL $GKHAL $SRC/init.msoc_trusty.rc"
else
  SRC=$ROOT/android/odm-security-vm
  need="$need $LAUNCHER $VMKMHAL $HWCRYPTO $PAYLOAD/trusty_security_vm.elf $PAYLOAD/security_vm_instance_id \
    $CF/vbmeta_system.img $SRC/init.msoc_security_vm.rc"
fi
for f in $need; do
  [ -e $f ] || die "missing $f"
done
export PATH=$CF/bin:$PATH
W=$(mktemp -d)
trap 'rm -rf "${W:?}"' EXIT

# a partition of the super image: lp <super> <partition> extract <out> | offset
lp() {
  python3 -I - "$@" <<'EOF'
import struct, sys
f = open(sys.argv[1], 'rb')
f.seek(4096)
geometry = f.read(4096)
assert struct.unpack_from('<I', geometry, 0)[0] == 0x616c4467, 'no LP geometry in the super image'
max_size = struct.unpack_from('<I', geometry, 40)[0]
f.seek(4096 * 3)
h = f.read(max_size)
assert struct.unpack_from('<I', h, 0)[0] == 0x414c5030, 'no LP metadata header'
hsize = struct.unpack_from('<I', h, 8)[0]
parts = struct.unpack_from('<III', h, 80)
exts = struct.unpack_from('<III', h, 92)
t = h[hsize:]
for i in range(parts[1]):
    name, attr, first, count, group = struct.unpack_from('<36sIIII', t, parts[0] + i * parts[2])
    if name.rstrip(b'\0').decode() == sys.argv[2]:
        extents = [struct.unpack_from('<QIQI', t, exts[0] + j * exts[2]) for j in range(first, first + count)]
        for sectors, kind, start, source in extents:
            assert kind == 0 and source == 0, 'extent is not plain data on the first device'
        if sys.argv[3] == 'offset':
            assert len(extents) == 1, 'more than one extent'
            print(extents[0][2] * 512)
            sys.exit(0)
        out = open(sys.argv[4], 'wb')
        for sectors, kind, start, source in extents:
            f.seek(start * 512)
            out.write(f.read(sectors * 512))
        sys.exit(0)
sys.exit('no partition %s in the super image' % sys.argv[2])
EOF
}
# the hashtree parameters of a stock image: hashtree <image> -> "salt algorithm"
hashtree() {
  local info salt halg
  info=$(avbtool info_image --image $1)
  salt=$(echo "$info" | awk '/Salt:/ {print $2; exit}')
  halg=$(echo "$info" | awk '/Hash Algorithm:/ {print $3; exit}')
  [ -n "$salt" ] && [ -n "$halg" ] || die "$1 has no hashtree footer"
  echo "$salt $halg"
}
# check owners, modes and labels in an ext4 image against a table: check_image <img> <table> <mount>
check_image() {
  python3 -I - "$@" <<'EOF'
import re, subprocess, sys
img, table, mount = sys.argv[1], sys.argv[2], sys.argv[3]
def dbg(cmd):
    return subprocess.run(['debugfs', '-R', cmd, img], capture_output=True, text=True).stdout
bad = 0
for line in open(table):
    path, label, uid, gid, mode = line.split()
    p = '/' + path[len(mount):].lstrip('/')
    st = dbg('stat ' + p)
    m = re.search(r'Mode:\s+(\d+).*?User:\s+(\d+)\s+Group:\s+(\d+)', st, re.S)
    ea = dbg('ea_get ' + p + ' security.selinux')
    got = (m.group(1)[-3:], m.group(2), m.group(3)) if m else None
    if got != (mode, uid, gid) or ('u:object_r:%s:s0' % label) not in ea:
        print('wrong in the image:', path, got, ea.strip(), file=sys.stderr)
        bad += 1
sys.exit(1 if bad else 0)
EOF
}

# 1. the stock odm_a out of the super image, unpacked
lp $CF/super.img odm_a extract $W/odm_stock.img
read -r salt halg <<< "$(hashtree $W/odm_stock.img)"
mkdir $W/root
fsck.erofs --extract=$W/root/odm $W/odm_stock.img > $W/erofs.log 2>&1 || { cat $W/erofs.log >&2; die "cannot unpack the stock odm"; }

# 2. the stock files with the labels and modes a device shows for them (find /odm with stat
#    on the stock image), then what this script adds. Columns: path, SELinux type, uid, gid,
#    mode. A stock file that is not in the table stops the build.
cat > $W/table <<'EOF'
odm                                                                         vendor_file                  0 0    755
odm/etc                                                                     vendor_configs_file          0 0    755
odm/etc/NOTICE.xml.gz                                                       vendor_configs_file          0 0    644
odm/etc/build.prop                                                          vendor_configs_file          0 0    600
odm/etc/fs_config_dirs                                                      vendor_configs_file          0 0    444
odm/etc/fs_config_files                                                     vendor_configs_file          0 0    444
odm/etc/group                                                               vendor_configs_file          0 0    644
odm/etc/passwd                                                              vendor_configs_file          0 0    644
odm/etc/selinux                                                             vendor_configs_file          0 0    755
odm/etc/selinux/odm_file_contexts                                           file_contexts_file           0 0    644
odm/etc/selinux/odm_hwservice_contexts                                      hwservice_contexts_file      0 0    644
odm/etc/selinux/odm_mac_permissions.xml                                     mac_perms_file               0 0    644
odm/etc/selinux/odm_property_contexts                                       property_contexts_file       0 0    644
odm/etc/selinux/odm_seapp_contexts                                          seapp_contexts_file          0 0    644
odm/etc/selinux/odm_sepolicy.cil                                            sepolicy_file                0 0    644
odm/etc/selinux/odm_service_contexts                                        vendor_service_contexts_file 0 0    644
odm/etc/selinux/precompiled_sepolicy                                        sepolicy_file                0 0    644
odm/etc/selinux/precompiled_sepolicy.plat_sepolicy_and_mapping.sha256       vendor_configs_file          0 0    644
odm/etc/selinux/precompiled_sepolicy.product_sepolicy_and_mapping.sha256    vendor_configs_file          0 0    644
odm/etc/selinux/precompiled_sepolicy.system_ext_sepolicy_and_mapping.sha256 vendor_configs_file          0 0    644
odm/lib                                                                     vendor_file                  0 0    755
odm/lib/modules                                                             vendor_file                  0 0    777
EOF
stock=$(cd $W/root && find odm | LC_ALL=C sort)
[ "$stock" = "$(awk '{print $1}' $W/table | LC_ALL=C sort)" ] \
  || die "the stock odm does not hold the files this script knows: $(echo "$stock" | tr '\n' ' ')"
[ ! -s $W/root/odm/etc/selinux/odm_file_contexts ] || die "the stock odm_file_contexts is not empty"
[ ! -e $W/root/odm/etc/ueventd.rc ] || die "the stock odm has a ueventd.rc"
cat >> $W/table <<'EOF'
odm/bin                                                                     vendor_file                  0 2000 751
odm/bin/storageproxyd                                                       tee_exec                     0 2000 755
odm/etc/init                                                                vendor_configs_file          0 0    755
odm/etc/ueventd.rc                                                          vendor_configs_file          0 0    644
EOF
# The stock fstab with one line more: vold's sdcard on UFS unit 2, next to the one for the
# virtio-blk disk. fs_mgr looks in /odm/etc first. The stock file is the one of the vendor
# ramdisk, the same as in /vendor/etc.
FSTAB=fstab.cf.f2fs.hctr2
cat >> $W/table <<EOF
odm/etc/$FSTAB                                                      vendor_configs_file          0 0    644
EOF
mkdir -p $W/vb
$CF/bin/unpack_bootimg --boot_img $CF/vendor_boot.img --out $W/vb > /dev/null
$CF/bin/lz4 -dc $W/vb/vendor_ramdisk00 2>/dev/null | ( cd $W/vb && cpio -idu --quiet "*/etc/$FSTAB" )
fstab=$(find $W/vb -name $FSTAB)
sdline='/devices/*/block/vdc auto auto defaults voldmanaged=sdcard1:auto,encryptable=userdata'
[ "$(grep -cxF "$sdline" "$fstab")" = 1 ] || die "the stock fstab has no line for the sdcard this script knows"
awk -v old="$sdline" -v new="/devices/platform/38100000.ufs/*:2/block/sd* ${sdline#* }" \
  '{ print } $0 == old { print new }' "$fstab" > $W/root/odm/etc/$FSTAB
mkdir -p $W/root/odm/bin $W/root/odm/etc/init
install -m 755 $SPD $W/root/odm/bin/storageproxyd
cp $SRC/ueventd.rc $W/root/odm/etc/ueventd.rc
cp $SRC/odm_file_contexts $W/root/odm/etc/selinux/odm_file_contexts
if [ $CFG = tee ]; then
  cat >> $W/table <<'EOF'
odm/bin/hw                                                                  vendor_file                  0 2000 751
odm/bin/hw/android.hardware.security.keymint-service.trusty_tee             hal_keymint_default_exec     0 2000 755
odm/bin/hw/android.hardware.gatekeeper-service.trusty                       hal_gatekeeper_default_exec  0 2000 755
odm/etc/init/init.msoc_trusty.rc                                            vendor_configs_file          0 0    644
odm/etc/vintf                                                               vendor_configs_file          0 0    755
odm/etc/vintf/manifest                                                      vendor_configs_file          0 0    755
EOF
  mkdir -p $W/root/odm/bin/hw $W/root/odm/etc/vintf/manifest
  install -m 755 $KMHAL $W/root/odm/bin/hw/android.hardware.security.keymint-service.trusty_tee
  install -m 755 $GKHAL $W/root/odm/bin/hw/android.hardware.gatekeeper-service.trusty
  cp $SRC/init.msoc_trusty.rc $W/root/odm/etc/init/
else
  # the declarations of Android 17's packages com.android.hardware.keymint.trusty_system_vm and
  # com.android.hardware.gatekeeper.trusty_security_vm (device/generic/trusty/apex), and the
  # KeyMint feature of a release build (hardware/interfaces/security/keymint/aidl/default)
  cat >> $W/table <<'EOF'
odm/etc/init/init.msoc_security_vm.rc                                       vendor_configs_file          0 0    644
odm/bin/hw                                                                  vendor_file                  0 2000 751
odm/bin/hw/android.hardware.trusty.hwcryptohal-service                      hal_hwcrypto_default_exec    0 2000 755
odm/etc/vintf/manifest/android.hardware.security.see.hwcrypto-service.trusty.xml vendor_configs_file  0 0    644
odm/etc/vintf/manifest/android.hardware.security.see.hwcrypto.sharedsecret-service.trusty.xml vendor_configs_file 0 0 644
odm/etc/vintf                                                               vendor_configs_file          0 0    755
odm/etc/vintf/manifest                                                      vendor_configs_file          0 0    755
odm/etc/vintf/manifest/android.hardware.security.keymint-service.security_vm.xml vendor_configs_file   0 0    644
odm/etc/vintf/manifest/android.hardware.gatekeeper-service.security_vm.xml  vendor_configs_file          0 0    644
odm/etc/permissions                                                         vendor_configs_file          0 0    755
odm/etc/permissions/android.hardware.hardware_keystore.xml                  vendor_configs_file          0 0    644
EOF
  mkdir -p $W/root/odm/etc/vintf/manifest $W/root/odm/etc/permissions
  cp $SRC/init.msoc_security_vm.rc $W/root/odm/etc/init/
  mkdir -p $W/root/odm/bin/hw
  install -m 755 $HWCRYPTO $W/root/odm/bin/hw/android.hardware.trusty.hwcryptohal-service
  cp $TT/hardware/interfaces/security/see/hwcrypto/default/android.hardware.security.see.hwcrypto-service.trusty.xml \
     $TT/hardware/interfaces/security/see/hwcrypto/default/android.hardware.security.see.hwcrypto.sharedsecret-service.trusty.xml \
     $W/root/odm/etc/vintf/manifest/
  cp $TT/system/core/trusty/keymint/android.hardware.security.keymint-service.security_vm.xml \
     $TT/system/core/trusty/gatekeeper/android.hardware.gatekeeper-service.security_vm.xml \
     $W/root/odm/etc/vintf/manifest/
  cp $TT/hardware/interfaces/security/keymint/aidl/default/android.hardware.hardware_keystore_V5.xml \
     $W/root/odm/etc/permissions/android.hardware.hardware_keystore.xml
fi
# both: attestation with the keys provisioned into KeyMint (scripts/attestation_provision.sh: the
# AOSP test keybox), not keys from the RKP server. Cuttlefish's vendor build.prop makes the device
# RKP-only (remote_provisioning.tee.rkp_only=1): keystore2 then asks RKPD, which needs the RKP
# server and this device has none ("OUT_OF_KEYS_PENDING_INTERNET_CONNECTIVITY", 14 CTS failures).
# odm's build.prop is read after vendor's; a development device setting, not a product one.
printf '\n# msoc: attestation with the provisioned keys, no RKP server (scripts/trusty_hals_build.sh)\nremote_provisioning.tee.rkp_only=0\n' \
  >> $W/root/odm/etc/build.prop
# both: the Secretkeeper HAL (scripts/keymint_hal_build.sh) for the Secretkeeper TA of the TEE,
# declared as ISecretkeeper/default. Its domain, its service and its access to the Trusty device
# are in the stock policy (hal_secretkeeper_default, hal_secretkeeper_server); Cuttlefish's own
# Secretkeeper package declares only ISecretkeeper/nonsecure. The bootloader puts the TA's key in
# pvmfw's reference DT (bootloader/app/exynos_main/boot/pvmfw.c).
cat >> $W/table <<'EOF'
odm/bin/hw/android.hardware.security.secretkeeper.trusty                    hal_secretkeeper_default_exec 0 2000 755
odm/etc/init/android.hardware.security.secretkeeper.trusty.rc               vendor_configs_file          0 0    644
odm/etc/vintf/manifest/android.hardware.security.secretkeeper.trusty.xml    vendor_configs_file          0 0    644
EOF
install -m 755 $SKHAL $W/root/odm/bin/hw/android.hardware.security.secretkeeper.trusty
cp $ROOT/android/secretkeeper/android.hardware.security.secretkeeper.trusty.rc $W/root/odm/etc/init/
cp $TT/system/core/trusty/secretkeeper/android.hardware.security.secretkeeper.trusty.xml \
   $W/root/odm/etc/vintf/manifest/

# 2b. the policy. Both configurations: the storage proxy's rules for RPMB on UFS
#     (android/odm-trusty/storageproxyd.cil) go into the odm part.
#     vm: the security VM needs rules that Cuttlefish's system_ext policy lacks: the
#     rules of Android 17's reference device (device/generic/trusty, sepolicy/system_ext/private:
#     trusty_security_vm_launcher.te, gatekeeperd.te, keystore.te, hal_keymint_system.te): FF-A
#     for the VM ("guest_ffa_tee_service") and IPC_OWNER for the launcher; the launcher
#     registering the KeyMint device, SecureClock, remotely provisioned component and
#     provisioning accessors; Gatekeeper, keystore and the system_ext KeyMint HAL calling the
#     launcher and using the vsock connections the VM manager makes for them. Two more that the
#     reference device does not have: servicemanager calling the KeyMint HAL back when the
#     service it waits for appears (without it the HAL waits for ICommService forever and never
#     sends the boot values), and the HAL setting trusty.security_vm.keymint.ready
#     (patches/trusty-system-core, android/odm-security-vm/init.msoc_security_vm.rc). Written as
#     the CIL the policy compiler makes of those macros (add_service, binder_call, set_prop).
#     The Android build precompiles the device's policy onto odm together with the hashes of
#     the platform, system_ext and product parts it was made from; with a changed system_ext
#     the hashes differ and init compiles the policy at every boot (6 s here). As the build
#     does, compile it again: build/secilc/secilc with the arguments that give the stock policy
#     byte for byte (checked first), and keep the new system_ext hash next to it.
[ -x $SECILC ] || die "no $SECILC: run scripts/secilc_build.sh"
SEP=$W/sepolicy
mkdir -p $SEP
for p in system system_ext product vendor; do
  d=/etc/selinux; [ $p = system ] && d=/system/etc/selinux
  fsck.erofs --offset=$(lp $CF/super.img ${p}_a offset) --extract=$SEP/$p --path=$d $CF/super.img \
    > /dev/null 2>&1 || die "cannot read $d of $p from the super image"
done
vers=$(cat $SEP/vendor/plat_sepolicy_vers.txt) gvers=$(cat $SEP/vendor/genfs_labels_version.txt)
O=$W/root/odm/etc/selinux
pvers=$(python3 -I -c 'import struct, sys
d = open(sys.argv[1], "rb").read()
assert struct.unpack_from("<I", d, 0)[0] == 0xf97cff8c, "not a binary policy"
n = struct.unpack_from("<I", d, 4)[0]
print(struct.unpack_from("<I", d, 8 + n)[0])' $O/precompiled_sepolicy)
# the stock parts are those the stock policy was made from
for p in system:plat system_ext:system_ext product:product; do
  [ "$(cat $SEP/${p%%:*}/${p##*:}_sepolicy_and_mapping.sha256)" = \
    "$(cat $O/precompiled_sepolicy.${p##*:}_sepolicy_and_mapping.sha256)" ] \
    || die "the stock precompiled policy was not made from the stock ${p%%:*} policy"
done
[ "$(cat $SEP/system_ext/system_ext_sepolicy.cil $SEP/system_ext/mapping/$vers.cil | sha256sum | cut -c1-64)" = \
  "$(cat $SEP/system_ext/system_ext_sepolicy_and_mapping.sha256)" ] \
  || die "cannot tell how system_ext_sepolicy_and_mapping.sha256 was made"
compile() {   # <output>: as init does it (system/core/init/selinux.cpp), plus -O as the build
  local args=($SEP/system/plat_sepolicy.cil -m -M true -G -O -c $pvers
              $SEP/system/mapping/$vers.cil -o $1 -f /dev/null)
  [ -f $SEP/system/mapping/$vers.compat.cil ] && args+=($SEP/system/mapping/$vers.compat.cil)
  args+=($SEP/system_ext/system_ext_sepolicy.cil $SEP/system_ext/mapping/$vers.cil)
  [ -f $SEP/system_ext/mapping/$vers.compat.cil ] && args+=($SEP/system_ext/mapping/$vers.compat.cil)
  args+=($SEP/product/product_sepolicy.cil $SEP/product/mapping/$vers.cil
         $SEP/vendor/plat_pub_versioned.cil $SEP/vendor/vendor_sepolicy.cil $O/odm_sepolicy.cil)
  [ -f $SEP/system/plat_sepolicy_genfs_$gvers.cil ] && args+=($SEP/system/plat_sepolicy_genfs_$gvers.cil)
  $SECILC "${args[@]}"
}
compile $W/stock_policy > $W/secilc.log 2>&1 || { cat $W/secilc.log >&2; die "secilc failed on the stock policy"; }
cmp -s $W/stock_policy $O/precompiled_sepolicy \
  || die "secilc does not give the stock precompiled policy from the stock parts"
cat $ROOT/android/odm-trusty/storageproxyd.cil >> $O/odm_sepolicy.cil
if [ $CFG = vm ]; then
  cat >> $SEP/system_ext/system_ext_sepolicy.cil <<'EOF'
(allow trusty_security_vm_launcher guest_ffa_tee_service (tee_service (use)))
(allow trusty_security_vm_launcher self (capability (ipc_owner)))
(allow trusty_security_vm_launcher self (cap_userns (ipc_owner)))
(allow trusty_security_vm_launcher accessor_trusty_keymint_provisioning_thal_service (service_manager (add find)))
(allow trusty_security_vm_launcher accessor_trusty_keymint_device_service (service_manager (add find)))
(allow trusty_security_vm_launcher accessor_trusty_keymint_secureclock_service (service_manager (add find)))
(allow trusty_security_vm_launcher accessor_trusty_keymint_remotelyprovisionedcomponent_service (service_manager (add find)))
(allow gatekeeperd trusty_security_vm_launcher (binder (call transfer)))
(allow trusty_security_vm_launcher gatekeeperd (binder (transfer)))
(allow gatekeeperd trusty_security_vm_launcher (fd (use)))
(allow gatekeeperd accessor_trusty_gatekeeper_service (service_manager (find)))
(allow gatekeeperd early_virtmgr_domain (fd (use)))
(allow gatekeeperd early_virtmgr_domain (vsock_socket (read write getattr getopt)))
(allow keystore trusty_security_vm_launcher (binder (call transfer)))
(allow trusty_security_vm_launcher keystore (binder (transfer)))
(allow keystore trusty_security_vm_launcher (fd (use)))
(allow keystore early_virtmgr_domain (fd (use)))
(allow keystore self (vsock_socket (read write getattr getopt)))
(allow keystore early_virtmgr_domain (vsock_socket (read write)))
(allow keystore accessor_trusty_hwcrypto_sharedsecret_service (service_manager (find)))
(allow hal_keymint_system trusty_security_vm_launcher (binder (call transfer)))
(allow trusty_security_vm_launcher hal_keymint_system (binder (transfer)))
(allow hal_keymint_system trusty_security_vm_launcher (fd (use)))
(allow servicemanager hal_keymint_system (binder (call transfer)))
(type trusty_security_vm_keymint_ready_prop)
(roletype object_r trusty_security_vm_keymint_ready_prop)
(typeattributeset property_type (trusty_security_vm_keymint_ready_prop))
(typeattributeset system_property_type (trusty_security_vm_keymint_ready_prop))
(allow hal_keymint_system property_socket (sock_file (write)))
(allow hal_keymint_system init (unix_stream_socket (connectto)))
(allow hal_keymint_system trusty_security_vm_keymint_ready_prop (property_service (set)))
(allow hal_keymint_system trusty_security_vm_keymint_ready_prop (file (read getattr map open)))
EOF
  cat $SEP/system_ext/system_ext_sepolicy.cil $SEP/system_ext/mapping/$vers.cil | sha256sum | cut -c1-64 \
    > $SEP/system_ext/system_ext_sepolicy_and_mapping.sha256
  cp $SEP/system_ext/system_ext_sepolicy_and_mapping.sha256 $O/precompiled_sepolicy.system_ext_sepolicy_and_mapping.sha256
fi
compile $O/precompiled_sepolicy > $W/secilc.log 2>&1 || { cat $W/secilc.log >&2; die "secilc failed on the new policy"; }
[ "$(cd $W/root && find odm | LC_ALL=C sort)" = "$(awk '{print $1}' $W/table | LC_ALL=C sort)" ] \
  || die "the new odm tree and the table differ"
# e2fsdroid looks the root directory up as "" and everything else with the mount point
awk '{p = $1; if (p == "odm") p = ""; print p, $3, $4, $5}' $W/table > $W/fs_config
awk '{p = $1; gsub(/\./, "\\.", p); print "/" p, "u:object_r:" $2 ":s0"}' $W/table > $W/file_contexts
# ext4 brings a lost+found directory that the stock (erofs) image does not have
echo "odm/lost+found 0 0 700" >> $W/fs_config
echo '/odm/lost\+found u:object_r:vendor_file:s0' >> $W/file_contexts
find $W/root -exec touch -h -d @0 {} +

# 3. ext4 image with those owners, modes and labels; hashtree footer as the stock odm has it
odm_fs=$ODM_FS_SIZE odm_size=$ODM_SIZE
mkuserimg_mke2fs --journal_size 0 --timestamp 0 --fs_config $W/fs_config --label odm \
  --reserved_percent 0 --mke2fs_uuid 6d736f63-6f64-6d5f-7472-757374790000 \
  --mke2fs_hash_seed 6d736f63-6f64-6d5f-7472-757374790001 \
  $W/root/odm $W/odm.img ext4 /odm $odm_fs $W/file_contexts > $W/mkfs.log 2>&1 \
  || { cat $W/mkfs.log >&2; die "mkuserimg_mke2fs failed"; }
avbtool add_hashtree_footer --image $W/odm.img --partition_name odm --partition_size $odm_size \
  --hash_algorithm $halg --salt $salt
avbtool verify_image --image $W/odm.img > /dev/null || die "avbtool verify_image fails on the new odm"
check_image $W/odm.img $W/table odm || die "the new odm does not hold what the table says"

# 3b. vm: system_ext. The stock files keep the owners and modes of Android's fs_config
#     defaults and get their labels from the platform's and system_ext's file_contexts, as
#     the Android build makes the image (android/images/system_ext_table.py; the result for
#     the stock files equals what a device shows, logs/344_*). Then the files of the security VM.
if [ $CFG = vm ]; then
  lp $CF/super.img system_ext_a extract $W/system_ext_stock.img
  read -r xsalt xhalg <<< "$(hashtree $W/system_ext_stock.img)"
  mkdir $W/xroot
  fsck.erofs --extract=$W/xroot/system_ext $W/system_ext_stock.img > $W/erofs_x.log 2>&1 \
    || { cat $W/erofs_x.log >&2; die "cannot unpack the stock system_ext"; }
  rm $W/system_ext_stock.img
  sysoff=$(lp $CF/super.img system_a offset)
  fsck.erofs --offset=$sysoff --extract=$W/plat_file_contexts \
    --path=/system/etc/selinux/plat_file_contexts $CF/super.img > /dev/null 2>&1 \
    || die "cannot read plat_file_contexts from the system image"
  X=$W/xroot/system_ext
  mkdir -p $X/bin/hw $X/etc/init $X/etc/avf $X/etc/vm/trusty_vm
  install -m 755 $LAUNCHER $X/bin/trusty_security_vm_launcher
  install -m 755 $VMKMHAL $X/bin/hw/android.hardware.security.keymint-service.trusty_system_vm
  # the launcher's init file as the Android.bp makes it from the template for the TEE trusted
  # HALs (not the placeholder ones): FF-A for the VM, 20 MiB
  sed -e 's@{{extra_vm_launcher_args}}@--allow-ffa @' -e 's@{{set_extra_properties}}@@' \
      -e 's@{{memory_size_mib}}@20@' -e 's@{{extra_interfaces}}@@' \
      $VIRT/security_vm/launcher/security_vm_launcher.rc.template > $X/etc/init/trusty_security_vm_launcher.rc
  cp $TT/system/core/trusty/keymint/android.hardware.security.keymint-service.rust.security_vm.rc \
     $X/etc/init/android.hardware.security.keymint-service.trusty_system_vm.rc
  cp $VIRT/common/early_vms.xml $X/etc/avf/early_vms.xml
  cp $VIRT/vm_profiles.json $X/etc/avf/vm_profiles.json
  cp $PAYLOAD/trusty_security_vm.elf $PAYLOAD/security_vm_instance_id $X/etc/vm/trusty_vm/
  cp $VIRT/security_vm/launcher/security_vm_rpc_services.json \
     $X/etc/vm/trusty_vm/security_vm_rpc_services-base.json
  # policy: the system_ext policy of step 2b (the one the precompiled policy on odm was made
  # from) and the context of the property the KeyMint HAL sets
  cp $SEP/system_ext/system_ext_sepolicy.cil $SEP/system_ext/system_ext_sepolicy_and_mapping.sha256 \
     $X/etc/selinux/
  printf 'trusty.security_vm.keymint.ready u:object_r:trusty_security_vm_keymint_ready_prop:s0 exact bool\n' \
    >> $X/etc/selinux/system_ext_property_contexts
  cat $W/plat_file_contexts $X/etc/selinux/system_ext_file_contexts > $W/x_file_contexts
  python3 -I $ROOT/android/images/system_ext_table.py $W/xroot system_ext $W/x_file_contexts > $W/xtable
  # the labels the policy gives the new files (checked in the image below)
  for p in bin/trusty_security_vm_launcher:trusty_security_vm_launcher_exec \
           bin/hw/android.hardware.security.keymint-service.trusty_system_vm:hal_keymint_system_exec; do
    grep -q "^system_ext/${p%%:*} ${p##*:} " $W/xtable || die "system_ext/${p%%:*} would not be labelled ${p##*:}"
  done
  awk '{p = $1; if (p == "system_ext") p = ""; print p, $3, $4, $5}' $W/xtable > $W/x_fs_config
  echo "system_ext/lost+found 0 0 700" >> $W/x_fs_config
  echo '/system_ext/lost\+found u:object_r:system_file:s0' >> $W/x_file_contexts
  find $W/xroot -exec touch -h -d @0 {} +
  used=$(du -s --block-size=4096 --apparent-size $W/xroot | awk '{print $1}')
  x_fs=$(( (used * 4096 * 12 / 10 / 1048576 + 16) * 1048576 ))      # 20 % and 16 MiB for metadata
  x_size=$(( (x_fs + x_fs / 50 + 4 * 1048576) / 4096 * 4096 ))      # hashtree, 4 KiB blocks
  mkuserimg_mke2fs --journal_size 0 --timestamp 0 --fs_config $W/x_fs_config --label system_ext \
    --reserved_percent 0 --mke2fs_uuid 6d736f63-7379-7365-7874-000000000000 \
    --mke2fs_hash_seed 6d736f63-7379-7365-7874-000000000001 \
    $X $W/system_ext.img ext4 /system_ext $x_fs $W/x_file_contexts > $W/mkfs_x.log 2>&1 \
    || { cat $W/mkfs_x.log >&2; die "mkuserimg_mke2fs failed for system_ext"; }
  avbtool add_hashtree_footer --image $W/system_ext.img --partition_name system_ext \
    --partition_size $x_size --hash_algorithm $xhalg --salt $xsalt
  avbtool verify_image --image $W/system_ext.img > /dev/null || die "avbtool verify_image fails on the new system_ext"
  check_image $W/system_ext.img $W/xtable system_ext || die "the new system_ext does not hold what the table says"
  rm -rf $W/xroot
fi

# 4. super image: a copy of the stock one (the file is mostly holes) with odm_a replaced
cp --sparse=always $CF/super.img $W/super.img
lpadd --readonly --replace $W/super.img odm_a $GROUP $W/odm.img > $W/lpadd.log 2>&1 \
  || { cat $W/lpadd.log >&2; die "lpadd failed"; }
if [ $CFG = vm ]; then
  lpadd --readonly --replace $W/super.img system_ext_a $SYS_GROUP $W/system_ext.img > $W/lpadd_x.log 2>&1 \
    || { cat $W/lpadd_x.log >&2; die "lpadd failed for system_ext"; }
fi
for p in odm $([ $CFG = vm ] && echo system_ext); do
  lp $W/super.img ${p}_a extract $W/back.img
  cmp -s $W/back.img $W/$p.img || die "${p}_a of the new super image is not the new $p image"
  rm $W/back.img
done

# 5. vbmeta: every descriptor of the vbmeta of scripts/vendor_boot_build.sh, the odm hashtree
#    from the new image (avbtool keeps the last descriptor it sees for a partition name)
remake_vbmeta() {   # <old> <new> <partition> <image>
  local vinfo
  vinfo=$(avbtool info_image --image $1)
  avbtool make_vbmeta_image --output $2 \
    --key $KEY --algorithm "$(echo "$vinfo" | awk '/^Algorithm:/ {print $2}')" \
    --rollback_index "$(echo "$vinfo" | awk '/^Rollback Index:/ {print $3}')" \
    --flags "$(echo "$vinfo" | awk '/^Flags:/ {print $2; exit}')" \
    --include_descriptors_from_image $1 \
    --include_descriptors_from_image $4
  truncate -s 65536 $2      # the size cvd pads a vbmeta image to; see scripts/vendor_boot_build.sh
  norm() { avbtool info_image --image $1 | awk '
    /descriptor:$/ { if (d != "") print d; d = $0; next }
    d != "" { d = d " | " $0 }
    END { if (d != "") print d }' | sed 's/  */ /g' | LC_ALL=C sort; }
  norm $1 > $W/a; norm $2 > $W/b
  [ "$(grep -v "Partition Name: $3 |" $W/a)" = "$(grep -v "Partition Name: $3 |" $W/b)" ] \
    || die "the new $(basename $2) differs from the old one in more than the $3 hashtree"
  local root
  root=$(avbtool info_image --image $4 | awk '/Root Digest:/ {print $3; exit}')
  grep "Partition Name: $3 |" $W/b | grep -q "Root Digest: $root" \
    || die "the new $(basename $2) does not carry the root digest of the new $3"
}
remake_vbmeta $AB/vbmeta.img $W/vbmeta.img odm $W/odm.img
if [ $CFG = vm ]; then
  # vbmeta_system is chained from vbmeta by key: the new one must be signed with that key
  pub=$(avbtool extract_public_key --key $KEY --output /dev/stdout | sha1sum | awk '{print $1}')
  avbtool info_image --image $AB/vbmeta.img | grep -A3 'Partition Name: *vbmeta_system' | grep -q "$pub" \
    || die "vbmeta does not chain vbmeta_system with the key $KEY"
  remake_vbmeta $CF/vbmeta_system.img $W/vbmeta_system.img system_ext $W/system_ext.img
fi

# 6. the set: images, the product directory cvd is pointed at (the product directory of
#    scripts/vendor_boot_build.sh with these images in place of its own), the record
S=$OUT.new.$$
rm -rf "${S:?}"
mkdir -p $S/product
mv $W/super.img $W/vbmeta.img $W/odm.img $S/
own="super.img vbmeta.img"
if [ $CFG = vm ]; then
  mv $W/system_ext.img $W/vbmeta_system.img $S/
  own="$own vbmeta_system.img"
fi
for f in $AB/product/*; do
  case " $own " in *" $(basename $f) "*) ;; *) ln -s "$(readlink -f $f)" $S/product/ ;; esac
done
for f in $own; do ln -s ../$f $S/product/; done
inputs $CFG > $S/inputs.txt
old=$OUT.old.$$
[ ! -e $OUT ] || mv $OUT $old
mv $S $OUT
rm -rf "${old:?}"
echo "configuration $CFG; odm: $(stat -c %s $OUT/odm.img) bytes"
[ $CFG = vm ] && echo "system_ext: $(stat -c %s $OUT/system_ext.img) bytes"
ls -la $OUT/product | awk '{print $9, $10, $11}' | grep -E 'super|vbmeta|vendor_boot'
