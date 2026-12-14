#!/bin/bash
# Android images for KeyMint and Gatekeeper in Trusty.
#
# The stock Cuttlefish image runs KeyMint and Gatekeeper as software in the normal world.
# This script makes the set of images with which Android uses the trusted apps in Trusty:
#
#   odm       the stock odm partition (as ext4) plus
#               /odm/bin/hw/android.hardware.security.keymint-service.trusty_tee
#               /odm/bin/hw/android.hardware.gatekeeper-service.trusty
#               /odm/bin/storageproxyd
#               /odm/lib64/: libtrusty.so and the five other libraries these programs
#                 need that the device's vendor side does not have
#               /odm/etc/init/init.msoc_trusty.rc, /odm/etc/ueventd.rc,
#               /odm/etc/selinux/odm_file_contexts            (android/odm-trusty)
#             The KeyMint HAL is the Android 17 one built by scripts/keymint_hal_build.sh
#             (KeyMint interface V5). The Gatekeeper HAL, storageproxyd and the libraries are
#             taken, unchanged, from the Android build the Trusty tree has as a prebuilt
#             (src/trusty/trusty/prebuilts/aosp, target qemu_trusty_arm64, Android 16); the
#             Gatekeeper HAL's interface library needs the KeyMint V4 and secure clock ones.
#             The stock SELinux policy already has the domains and rules they run under;
#             only labels are added.
#   super     the stock super.img with odm_a replaced
#   vbmeta    the vbmeta of scripts/vendor_boot_build.sh with the hashtree of the new odm
#
# Usage: scripts/trusty_hals_build.sh            build into build/android-trusty
#        scripts/trusty_hals_build.sh --check    is build/android-trusty complete and made
#                                                from what is there now? (exit 0 yes, 1 no,
#                                                2 it does not exist)
# scripts/s1_launch.sh uses the set when --check passes. Run scripts/vendor_boot_build.sh
# first: the Trusty driver has to be loaded at boot, and the vbmeta is made from its vbmeta.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
CF=$ROOT/cf/arm64
AB=${MSOC_ANDROID_OUT:-$ROOT/build/android}
OUT=${MSOC_TRUSTY_HALS_OUT:-$ROOT/build/android-trusty}
SRC=$ROOT/android/odm-trusty
TF=$ROOT/src/trusty/trusty/prebuilts/aosp/pristine/qemu_trusty_arm64-target_files-13220976.zip
KMHAL=$ROOT/build/keymint-hal/android.hardware.security.keymint-service.trusty_tee
KEY=$ROOT/src/avb/test/data/testkey_rsa4096.pem
GROUP=google_vendor_dynamic_partitions_a
ODM_SIZE=$((8 * 1024 * 1024))          # the new odm partition, with the hashtree
ODM_FS_SIZE=$((7 * 1024 * 1024))
die() { echo "$*" >&2; exit 1; }

# what the set is made from: small files by content, the two large ones by size and time
inputs() {
  ( cd $ROOT && sha256sum scripts/trusty_hals_build.sh android/odm-trusty/* \
      ${AB#$ROOT/}/vbmeta.img ${KEY#$ROOT/} )
  stat -c '%s %Y %n' $CF/super.img $TF
  sha256sum $KMHAL
}

if [ "${1:-}" = "--check" ]; then
  [ -e $OUT ] || { echo "$OUT does not exist"; exit 2; }
  for f in super.img vbmeta.img odm.img inputs.txt product/super.img product/vbmeta.img; do
    [ -e $OUT/$f ] || { echo "$OUT/$f is missing"; exit 1; }
  done
  [ -e $AB/vbmeta.img ] || { echo "$AB/vbmeta.img is missing (scripts/vendor_boot_build.sh)"; exit 1; }
  [ "$(inputs 2>/dev/null)" = "$(cat $OUT/inputs.txt)" ] \
    || { echo "$OUT is older than what it is made from"; exit 1; }
  exit 0
fi
[ $# -eq 0 ] || die "usage: $0 [--check]"
for f in $CF/super.img $TF $KMHAL $KEY $AB/vbmeta.img $SRC/init.msoc_trusty.rc; do
  [ -e $f ] || die "missing $f"
done
export PATH=$CF/bin:$PATH
W=$(mktemp -d)
trap 'rm -rf "${W:?}"' EXIT

# 1. the stock odm_a out of the super image, unpacked
python3 - $CF/super.img odm_a $W/odm_stock.img <<'EOF'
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
        out = open(sys.argv[3], 'wb')
        for j in range(first, first + count):
            sectors, kind, start, source = struct.unpack_from('<QIQI', t, exts[0] + j * exts[2])
            assert kind == 0 and source == 0, 'extent is not plain data on the first device'
            f.seek(start * 512)
            out.write(f.read(sectors * 512))
        sys.exit(0)
sys.exit('no partition %s in the super image' % sys.argv[2])
EOF
info=$(avbtool info_image --image $W/odm_stock.img)
salt=$(echo "$info" | awk '/Salt:/ {print $2; exit}')
halg=$(echo "$info" | awk '/Hash Algorithm:/ {print $3; exit}')
[ -n "$salt" ] && [ -n "$halg" ] || die "the stock odm has no hashtree footer"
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
odm/bin/hw                                                                  vendor_file                  0 2000 751
odm/bin/hw/android.hardware.security.keymint-service.trusty_tee             hal_keymint_default_exec     0 2000 755
odm/bin/hw/android.hardware.gatekeeper-service.trusty                       hal_gatekeeper_default_exec  0 2000 755
odm/bin/storageproxyd                                                       tee_exec                     0 2000 755
odm/lib64                                                                   vendor_file                  0 0    755
odm/lib64/android.hardware.gatekeeper-V1-ndk.so                             vendor_file                  0 0    644
odm/lib64/android.hardware.security.keymint-V4-ndk.so                       vendor_file                  0 0    644
odm/lib64/android.hardware.security.secureclock-V1-ndk.so                   vendor_file                  0 0    644
odm/lib64/libgatekeeper.so                                                  vendor_file                  0 0    644
odm/lib64/libhardware_legacy.so                                             vendor_file                  0 0    644
odm/lib64/libtrusty.so                                                      vendor_file                  0 0    644
odm/etc/init                                                                vendor_configs_file          0 0    755
odm/etc/init/init.msoc_trusty.rc                                            vendor_configs_file          0 0    644
odm/etc/ueventd.rc                                                          vendor_configs_file          0 0    644
EOF
mkdir -p $W/root/odm/bin/hw $W/root/odm/lib64 $W/root/odm/etc/init
python3 -I - $TF $W/root/odm <<'EOF'
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
for src, dst in (('VENDOR/bin/hw/android.hardware.gatekeeper-service.trusty', 'bin/hw/android.hardware.gatekeeper-service.trusty'),
                 ('VENDOR/bin/storageproxyd', 'bin/storageproxyd')) + tuple(
                 ('VENDOR/lib64/' + lib, 'lib64/' + lib) for lib in (
                     # what the three programs need and the device's vendor side does not
                     # have (/vendor/lib64, or a library of the system that vendor programs
                     # may use); without one of them the program does not start
                     'android.hardware.gatekeeper-V1-ndk.so',
                     'android.hardware.security.keymint-V4-ndk.so',
                     'android.hardware.security.secureclock-V1-ndk.so',
                     'libgatekeeper.so', 'libhardware_legacy.so', 'libtrusty.so')):
    open(sys.argv[2] + '/' + dst, 'wb').write(z.read(src))
EOF
install -m 755 $KMHAL $W/root/odm/bin/hw/android.hardware.security.keymint-service.trusty_tee
cp $SRC/init.msoc_trusty.rc $W/root/odm/etc/init/
cp $SRC/ueventd.rc $W/root/odm/etc/ueventd.rc
cp $SRC/odm_file_contexts $W/root/odm/etc/selinux/odm_file_contexts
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
mkuserimg_mke2fs --journal_size 0 --timestamp 0 --fs_config $W/fs_config --label odm \
  --reserved_percent 0 --mke2fs_uuid 6d736f63-6f64-6d5f-7472-757374790000 \
  --mke2fs_hash_seed 6d736f63-6f64-6d5f-7472-757374790001 \
  $W/root/odm $W/odm.img ext4 /odm $ODM_FS_SIZE $W/file_contexts > $W/mkfs.log 2>&1 \
  || { cat $W/mkfs.log >&2; die "mkuserimg_mke2fs failed"; }
avbtool add_hashtree_footer --image $W/odm.img --partition_name odm --partition_size $ODM_SIZE \
  --hash_algorithm $halg --salt $salt
avbtool verify_image --image $W/odm.img > /dev/null || die "avbtool verify_image fails on the new odm"
# what the image holds, read back: every path with its owner, mode and label
python3 - $W/odm.img $W/table <<'EOF'
import re, subprocess, sys
img, table = sys.argv[1], sys.argv[2]
def dbg(cmd):
    return subprocess.run(['debugfs', '-R', cmd, img], capture_output=True, text=True).stdout
bad = 0
for line in open(table):
    path, label, uid, gid, mode = line.split()
    p = '/' + path[len('odm'):].lstrip('/')
    st = dbg('stat ' + p)
    m = re.search(r'Mode:\s+(\d+).*?User:\s+(\d+)\s+Group:\s+(\d+)', st, re.S)
    ea = dbg('ea_get ' + p + ' security.selinux')
    got = (m.group(1)[-3:], m.group(2), m.group(3)) if m else None
    if got != (mode, uid, gid) or ('u:object_r:%s:s0' % label) not in ea:
        print('wrong in the image:', path, got, ea.strip(), file=sys.stderr)
        bad += 1
sys.exit(1 if bad else 0)
EOF

# 4. super image: a copy of the stock one (the file is mostly holes) with odm_a replaced
cp --sparse=always $CF/super.img $W/super.img
lpadd --readonly --replace $W/super.img odm_a $GROUP $W/odm.img > $W/lpadd.log 2>&1 \
  || { cat $W/lpadd.log >&2; die "lpadd failed"; }
python3 - $W/super.img odm_a $W/odm.img <<'EOF'
import struct, sys
f = open(sys.argv[1], 'rb')
f.seek(4096)
max_size = struct.unpack_from('<I', f.read(4096), 40)[0]
f.seek(4096 * 3)
h = f.read(max_size)
hsize = struct.unpack_from('<I', h, 8)[0]
parts = struct.unpack_from('<III', h, 80)
exts = struct.unpack_from('<III', h, 92)
t = h[hsize:]
want = open(sys.argv[3], 'rb').read()
for i in range(parts[1]):
    name, attr, first, count, group = struct.unpack_from('<36sIIII', t, parts[0] + i * parts[2])
    if name.rstrip(b'\0').decode() == sys.argv[2]:
        got = b''
        for j in range(first, first + count):
            sectors, kind, start, source = struct.unpack_from('<QIQI', t, exts[0] + j * exts[2])
            f.seek(start * 512)
            got += f.read(sectors * 512)
        sys.exit(0 if got == want and attr & 1 else 'odm_a of the new super image is not the new odm image')
sys.exit('no odm_a in the new super image')
EOF

# 5. vbmeta: every descriptor of the vbmeta of scripts/vendor_boot_build.sh, the odm hashtree
#    from the new image (avbtool keeps the last descriptor it sees for a partition name)
vinfo=$(avbtool info_image --image $AB/vbmeta.img)
avbtool make_vbmeta_image --output $W/vbmeta.img \
  --key $KEY --algorithm "$(echo "$vinfo" | awk '/^Algorithm:/ {print $2}')" \
  --rollback_index "$(echo "$vinfo" | awk '/^Rollback Index:/ {print $3}')" \
  --flags "$(echo "$vinfo" | awk '/^Flags:/ {print $2; exit}')" \
  --include_descriptors_from_image $AB/vbmeta.img \
  --include_descriptors_from_image $W/odm.img
truncate -s 65536 $W/vbmeta.img      # the size cvd pads a vbmeta image to; see scripts/vendor_boot_build.sh
norm() { avbtool info_image --image $1 | awk '
  /descriptor:$/ { if (d != "") print d; d = $0; next }
  d != "" { d = d " | " $0 }
  END { if (d != "") print d }' | sed 's/  */ /g' | LC_ALL=C sort; }
norm $AB/vbmeta.img > $W/a; norm $W/vbmeta.img > $W/b
[ "$(grep -v 'Partition Name: odm |' $W/a)" = "$(grep -v 'Partition Name: odm |' $W/b)" ] \
  || die "the new vbmeta differs from the old one in more than the odm hashtree"
root=$(avbtool info_image --image $W/odm.img | awk '/Root Digest:/ {print $3; exit}')
grep 'Partition Name: odm |' $W/b | grep -q "Root Digest: $root" \
  || die "the new vbmeta does not carry the root digest of the new odm"

# 6. the set: images, the product directory cvd is pointed at (the product directory of
#    scripts/vendor_boot_build.sh with these two images in place of its own), the record
S=$OUT.new.$$
rm -rf "${S:?}"
mkdir -p $S/product
mv $W/super.img $W/vbmeta.img $W/odm.img $S/
for f in $AB/product/*; do
  case $(basename $f) in super.img|vbmeta.img) ;; *) ln -s "$(readlink -f $f)" $S/product/ ;; esac
done
ln -s ../super.img ../vbmeta.img $S/product/
inputs > $S/inputs.txt
old=$OUT.old.$$
[ ! -e $OUT ] || mv $OUT $old
mv $S $OUT
rm -rf "${old:?}"
echo "odm: $(stat -c %s $OUT/odm.img) bytes, root digest $root"
ls -la $OUT/product | awk '{print $9, $10, $11}' | grep -E 'super|vbmeta|vendor_boot'
