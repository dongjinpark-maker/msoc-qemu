#!/bin/bash
# Tests of scripts/vendor_boot_build.sh and of the image selection of scripts/s1_launch.sh.
# No device is needed and none is touched: everything is built into a temporary directory
# (MSOC_ANDROID_OUT), build/android and build/msoc are only read. Takes about 15 seconds.
#
# Usage: scripts/vendor_boot_test.sh
#   1 build        two builds give the same files, also under another umask
#   2 firmware     --check against machine.conf / config.sh variants: use (0) or stock (2)
#   3 stale        --check refuses (1) a set that is out of date, mixed or incomplete
#   4 vbmeta       the vbmeta comparison of the build accepts the built vbmeta and refuses
#                  a vbmeta that differs from the stock one in anything else
#   5 selection    a list made of arm_ffa alone carries its firmware requirement
#   6 launch       scripts/s1_launch.sh (a copy that prints the cvd command instead of running
#                  it): which product directory and which fstab it takes, and that it
#                  refuses a stale set.
#                  With the Trusty tree there: also the set of scripts/trusty_hals_build.sh
#                  (KeyMint and Gatekeeper in Trusty), built from the first set (adds a few
#                  seconds and 2 GB in the temporary directory)
# Needs the modules built (scripts/ko_build.sh arm_ffa trusty) and the downloaded inputs.
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
CF=$ROOT/cf/arm64
T=$CF/bin
VB=$ROOT/scripts/vendor_boot_build.sh
KEY=$ROOT/src/avb/test/data/testkey_rsa4096.pem
X=$(mktemp -d)
trap 'rm -rf "$X"' EXIT
fail=0
pass() { echo "PASS  $1${2:+ ($2)}"; }
bad()  { echo "FAIL  $1${2:+ ($2)}"; fail=1; }
expect() {   # name, wanted exit code, command...
  local name=$1 want=$2 rc; shift 2
  "$@" > $X/out.txt 2> $X/err.txt; rc=$?
  if [ $rc -eq $want ]; then pass "$name" "exit $rc$(head -1 $X/out.txt $X/err.txt 2>/dev/null | grep -v '^==>' | grep . | head -1 | sed "s#$X#<tmp>#g; s#$ROOT/##g; s/^/: /")"
  else bad "$name" "exit $rc, wanted $want: $(cat $X/out.txt $X/err.txt | head -3 | tr '\n' ' ')"; fi
}
sha() { sha256sum < $1 | cut -c1-16; }

echo "== 1 build"
if MSOC_ANDROID_OUT=$X/a $VB > $X/build_a.txt 2>&1 && MSOC_ANDROID_OUT=$X/b $VB > $X/build_b.txt 2>&1 \
   && ( umask 077; MSOC_ANDROID_OUT=$X/c $VB > $X/build_c.txt 2>&1 ); then
  pass "three builds" "$(grep '^modules at boot' $X/build_a.txt | sed 's/  *: /: /')"
  for f in vendor_boot.img vbmeta.img; do
    if cmp -s $X/a/$f $X/b/$f && cmp -s $X/a/$f $X/c/$f; then pass "same $f in all three (third under umask 077)" "sha256 $(sha $X/a/$f)"
    else bad "same $f in all three" "$(sha $X/a/$f) $(sha $X/b/$f) $(sha $X/c/$f)"; fi
  done
  stock_p=$($T/avbtool info_image --image $CF/vendor_boot.img | grep 'Prop:' | sort)
  new_p=$($T/avbtool info_image --image $X/a/vendor_boot.img | grep 'Prop:' | sort)
  [ "$stock_p" = "$new_p" ] && pass "vendor_boot footer keeps the stock properties" "$(echo "$new_p" | wc -l)" || bad "vendor_boot footer keeps the stock properties"
  [ -z "$(ls -d $X/a.new.* $X/a.old 2>/dev/null)" ] && pass "no staging directory left" || bad "no staging directory left"
else
  bad "three builds" "$(tail -2 $X/build_a.txt $X/build_b.txt $X/build_c.txt 2>/dev/null | tr '\n' ' ')"
  echo "RESULT FAIL"; exit 1
fi

echo "== 2 firmware"
printf 'MSOC_SECURE_OS=hafnium\nMSOC_SP=trusty\nMSOC_ESCA=1\nMSOC_FMP_TA=1\n' > $X/fw_trusty.conf
grep -v FMP_TA $X/fw_trusty.conf > $X/fw_no_fmp_ta.conf
grep -v ESCA $X/fw_trusty.conf   > $X/fw_no_esca.conf
printf 'MSOC_SECURE_OS=hafnium\nMSOC_SP=test\n'   > $X/fw_test_sp.conf
: > $X/fw_none.conf
echo MACHINE_SELECT=msoc > $X/wrap_msoc.sh
echo MACHINE_SELECT=virt > $X/wrap_virt.sh
printf 'MACHINE_SELECT=msoc\nSTORAGE_SELECT=ufs\n' > $X/wrap_ufs.sh
printf 'MACHINE_SELECT=msoc\nSTORAGE_SELECT=ufs\nUFS_OPTS=crypto-slots=0\n' > $X/wrap_ufs_nokeys.sh
export MSOC_ANDROID_OUT=$X/a
expect "Hafnium + Trusty partition, msoc: use"       0 $VB --check $X/fw_trusty.conf  $X/wrap_msoc.sh
expect "Hafnium + another partition: stock"          2 $VB --check $X/fw_test_sp.conf $X/wrap_msoc.sh
expect "no secure OS: stock"                         2 $VB --check $X/fw_none.conf    $X/wrap_msoc.sh
expect "Trusty without the FMP app: stock"           2 $VB --check $X/fw_no_fmp_ta.conf $X/wrap_msoc.sh
expect "no ESCA firmware: stock"                     2 $VB --check $X/fw_no_esca.conf $X/wrap_msoc.sh
expect "machine virt: stock"                         2 $VB --check $X/fw_trusty.conf  $X/wrap_virt.sh

echo "== 3 stale"
fresh() { rm -rf $X/s; cp -a $X/a $X/s; export MSOC_ANDROID_OUT=$X/s; }
chk() { expect "$1" 1 $VB --check $X/fw_trusty.conf $X/wrap_msoc.sh; }
fresh; sed -i '/trusty-ipc.ko$/ s/^..../0000/' $X/s/inputs.txt;          chk "a .ko built again since"
fresh; sed -i '/cf\/arm64\/vbmeta.img (without padding)$/ s/^..../0000/' $X/s/inputs.txt;  chk "stock vbmeta changed since"
fresh; sed -i 's/^module trusty: .*/module trusty: DEPENDS=() KO=(trusty-core)/' $X/s/inputs.txt; chk "module.conf changed since"
fresh; sed -i '/scripts\/vendor_boot_build.sh$/ s/^..../0000/' $X/s/inputs.txt; chk "build script changed since"
fresh; printf 'x' >> $X/s/vbmeta.img;                                    chk "vbmeta.img is not the one recorded"
fresh; cp $CF/vendor_boot.img $X/s/vendor_boot.img;                      chk "vendor_boot.img is not the one recorded (mixed set)"
fresh; rm $X/s/product/boot.img;                                         chk "a link of product/ is missing"
fresh; rm $X/s/product/vbmeta.img; ln -s $CF/vbmeta.img $X/s/product/;   chk "product/vbmeta.img points at the stock image"
fresh; sed -i '/^AUTOLOAD_SELECTION=/d' $X/s/autoload.conf;              chk "set of the earlier script version"
fresh; rm $X/s/autoload.conf;                                            chk "no autoload.conf"

echo "== 4 vbmeta"
export MSOC_ANDROID_OUT=$X/a
vinfo=$($T/avbtool info_image --image $CF/vbmeta.img)
alg=$(echo "$vinfo" | awk '/^Algorithm:/ {print $2}'); rbi=$(echo "$vinfo" | awk '/^Rollback Index:/ {print $3}')
finfo=$($T/avbtool info_image --image $CF/vendor_boot.img)
psize=$(echo "$finfo" | awk '/^Image size:/ {print $3}'); salt=$(echo "$finfo" | awk '/Salt:/ {print $2}' | head -1)
desc() {   # the new vendor_boot with a footer that has no property: the descriptor source
  cp $X/a/vendor_boot.img $1 && $T/avbtool erase_footer --image $1 \
    && $T/avbtool add_hash_footer --image $1 --partition_name vendor_boot --partition_size $psize --salt ${2:-$salt}
}
mk() {     # output, then make_vbmeta_image arguments that replace the defaults
  local o=$1; shift
  $T/avbtool make_vbmeta_image --output $o --include_descriptors_from_image $CF/vbmeta.img "$@"
}
desc $X/d.img; desc $X/d_salt.img 00112233
mk $X/v_same.img  --key $KEY --algorithm $alg --rollback_index $rbi --include_descriptors_from_image $X/d.img
mk $X/v_rbi.img   --key $KEY --algorithm $alg --rollback_index $((rbi + 1)) --include_descriptors_from_image $X/d.img
mk $X/v_prop.img  --key $KEY --algorithm $alg --rollback_index $rbi --include_descriptors_from_image $X/d.img --prop test.extra:1
mk $X/v_key.img   --key ${KEY%4096.pem}2048.pem --algorithm SHA256_RSA2048 --rollback_index $rbi --include_descriptors_from_image $X/d.img
mk $X/v_flags.img --key $KEY --algorithm $alg --rollback_index $rbi --flags 2 --include_descriptors_from_image $X/d.img
mk $X/v_salt.img  --key $KEY --algorithm $alg --rollback_index $rbi --include_descriptors_from_image $X/d_salt.img
mk $X/v_dup.img   --key $KEY --algorithm $alg --rollback_index $rbi --include_descriptors_from_image $X/a/vendor_boot.img
expect "the built vbmeta: accepted"                               0 $VB --compare-vbmeta $CF/vbmeta.img $X/a/vbmeta.img
expect "same content made here: accepted"                         0 $VB --compare-vbmeta $CF/vbmeta.img $X/v_same.img
expect "stock against stock (hash did not change): refused"       1 $VB --compare-vbmeta $CF/vbmeta.img $CF/vbmeta.img
expect "another rollback index: refused"                          1 $VB --compare-vbmeta $CF/vbmeta.img $X/v_rbi.img
expect "one more property: refused"                               1 $VB --compare-vbmeta $CF/vbmeta.img $X/v_prop.img
expect "another signing key and algorithm: refused"               1 $VB --compare-vbmeta $CF/vbmeta.img $X/v_key.img
expect "other flags: refused"                                     1 $VB --compare-vbmeta $CF/vbmeta.img $X/v_flags.img
expect "vendor_boot descriptor with another salt: refused"        1 $VB --compare-vbmeta $CF/vbmeta.img $X/v_salt.img
expect "footer properties taken in a second time: refused"        1 $VB --compare-vbmeta $CF/vbmeta.img $X/v_dup.img
expect "a file that is not a vbmeta: refused"                     1 $VB --compare-vbmeta $CF/vbmeta.img $X/fw_trusty.conf

echo "== 5 selection"
if MSOC_ANDROID_OUT=$X/f $VB arm_ffa > $X/build_f.txt 2>&1; then
  n=$(. $X/f/autoload.conf; echo "$AUTOLOAD_SELECTION | $AUTOLOAD_KO | $AUTOLOAD_NEEDS")
  [ "$n" = "explicit | ffa-core.ko ffa-module.ko | MSOC_SECURE_OS=hafnium" ] && pass "arm_ffa alone" "$n" || bad "arm_ffa alone" "$n"
  export MSOC_ANDROID_OUT=$X/f
  expect "arm_ffa alone, no secure OS: stock"        2 $VB --check $X/fw_none.conf    $X/wrap_msoc.sh
  expect "arm_ffa alone, Hafnium + another partition: use" 0 $VB --check $X/fw_test_sp.conf $X/wrap_msoc.sh
else
  bad "build with arm_ffa alone" "$(tail -2 $X/build_f.txt | tr '\n' ' ')"
fi
expect "unknown module: refused"                     1 env MSOC_ANDROID_OUT=$X/g $VB no_such_module

echo "== 6 launch"
# The copy: no look at running devices, the cvd command printed instead of run. --check is
# given the firmware file named in LAUNCH_FW; machine and storage come from LAUNCH_WRAP. The
# copy lies outside the repository, so it is told where the repository is.
L=$X/s1_launch.sh
sed -e 's/^if cvd fleet .*/if false; then/' \
    -e "s#^ROOT=.*#ROOT=$ROOT#" \
    -e 's/^exec sg kvm .*/echo "$CMD"/' \
    -e 's#vendor_boot_build.sh --check)#vendor_boot_build.sh --check $LAUNCH_FW $LAUNCH_WRAP)#' \
    -e 's#\$ROOT/scripts/qemu-wrap/config.sh#$LAUNCH_WRAP#' $ROOT/scripts/s1_launch.sh > $L
if [ "$(diff $ROOT/scripts/s1_launch.sh $L | grep -c '^>')" != 6 ]; then
  bad "copy of s1_launch.sh" "the six lines to replace were not found"
else
  launch() {   # name, wanted exit code, wanted --product_path ("" = none printed), environment...
    local name=$1 want=$2 path=$3 rc got; shift 3
    env LAUNCH_WRAP=$X/wrap_msoc.sh MSOC_TRUSTY_HALS_OUT=$X/no_trusty_hals "$@" bash $L > $X/out.txt 2> $X/err.txt; rc=$?
    got=$(sed -n 's/.*--product_path=\([^ ]*\).*/\1/p' $X/out.txt)
    if [ $rc -eq $want ] && [ "$got" = "$path" ]; then pass "$name" "exit $rc, $(head -1 $X/err.txt | sed "s#$X#<tmp>#g; s#$ROOT/##g")"
    else bad "$name" "exit $rc product_path '$got', wanted $want '$path': $(head -2 $X/err.txt | tr '\n' ' ')"; fi
  }
  rm -rf $X/s; cp -a $X/a $X/s; printf 'x' >> $X/s/vbmeta.img
  launch "set fits the firmware: its product directory" 0 $X/a/product MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf
  launch "MSOC_AUTOLOAD=0: stock"                       0 $CF          MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf MSOC_AUTOLOAD=0
  launch "another firmware: stock"                      0 $CF          MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_none.conf
  launch "nothing built: stock"                         0 $CF          MSOC_ANDROID_OUT=$X/none LAUNCH_FW=$X/fw_trusty.conf
  launch "mixed set: refused, no cvd command"           1 ""           MSOC_ANDROID_OUT=$X/s LAUNCH_FW=$X/fw_trusty.conf
  # Which keys /data gets. The driver in the set takes one kind (AUTOLOAD_FMP_KEYS).
  fstab() { sed -n 's/.*--extra_bootconfig_args_base64=\([^ ]*\).*/\1/p' $X/out.txt | base64 -d | tr ' ' '\n' | sed -n 's/^androidboot.fstab_suffix:=//p' | grep . || echo stock; }
  suffix() { [ "$(fstab)" = "$2" ] && pass "$1: fstab" "$2" || bad "$1: fstab" "$(fstab), wanted $2"; }
  fk=$(. $X/a/autoload.conf; echo $AUTOLOAD_FMP_KEYS)
  launch "UFS, stock vendor_boot: refused"              1 ""           MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf LAUNCH_WRAP=$X/wrap_ufs.sh MSOC_AUTOLOAD=0
  launch "UFS, firmware without the FMP app: refused"   1 ""           MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_no_fmp_ta.conf LAUNCH_WRAP=$X/wrap_ufs.sh
  if [ "$fk" = wrapped ]; then
    launch "UFS, wrapped keys, no Trusty HAL set: refused" 1 "" MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf LAUNCH_WRAP=$X/wrap_ufs.sh
    rm -rf $X/raw; cp -a $X/a $X/raw; sed -i 's/^AUTOLOAD_FMP_KEYS=.*/AUTOLOAD_FMP_KEYS=raw/' $X/raw/autoload.conf
    launch "UFS, driver for raw keys" 0 $X/raw/product MSOC_ANDROID_OUT=$X/raw LAUNCH_FW=$X/fw_trusty.conf LAUNCH_WRAP=$X/wrap_ufs.sh
    suffix "UFS, driver for raw keys" stock
    launch "UFS without key slots" 0 $X/a/product MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf LAUNCH_WRAP=$X/wrap_ufs_nokeys.sh
    suffix "UFS without key slots" stock
  else
    echo "SKIP  keys of /data (the UFS driver is built for: ${fk:-nothing}; wanted: wrapped, the default)"
  fi
  # KeyMint and Gatekeeper in Trusty (scripts/trusty_hals_build.sh): a set made from $X/a
  if [ ! -e $ROOT/src/trusty/trusty/prebuilts/aosp/pristine ]; then
    echo "SKIP  Trusty HAL set (no Trusty tree in src/trusty)"
  elif ! MSOC_ANDROID_OUT=$X/a MSOC_TRUSTY_HALS_OUT=$X/th $ROOT/scripts/trusty_hals_build.sh > $X/build_th.txt 2>&1; then
    bad "trusty_hals_build.sh" "$(tail -2 $X/build_th.txt | tr '\n' ' ')"
  else
    hals() { grep -o -e '--secure_hals=[^ ]*' $X/out.txt || echo none; }
    launch "Trusty HAL set: its product directory"        0 $X/th/product MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf MSOC_TRUSTY_HALS_OUT=$X/th
    [ "$(hals)" = "--secure_hals=oemlock,host_keymint_secure,host_gatekeeper_secure" ] \
      && pass "Trusty HAL set: host-backed HAL packages selected" "$(hals)" || bad "Trusty HAL set: HAL packages" "$(hals)"
    suffix "Trusty HAL set, virtio-blk" stock
    if [ "$fk" = wrapped ]; then
      launch "Trusty HAL set, UFS, wrapped keys" 0 $X/th/product MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf MSOC_TRUSTY_HALS_OUT=$X/th LAUNCH_WRAP=$X/wrap_ufs.sh
      suffix "Trusty HAL set, UFS, wrapped keys" msoc.ufs
    fi
    launch "MSOC_TRUSTY_HALS=0: the vendor_boot set"      0 $X/a/product  MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf MSOC_TRUSTY_HALS_OUT=$X/th MSOC_TRUSTY_HALS=0
    [ "$(hals)" = "none" ] && pass "MSOC_TRUSTY_HALS=0: HAL packages left alone" "$(hals)" || bad "MSOC_TRUSTY_HALS=0: HAL packages" "$(hals)"
    launch "MSOC_AUTOLOAD=0 with a Trusty HAL set: stock" 0 $CF           MSOC_ANDROID_OUT=$X/a LAUNCH_FW=$X/fw_trusty.conf MSOC_TRUSTY_HALS_OUT=$X/th MSOC_AUTOLOAD=0
    launch "Trusty HAL set of another vendor_boot set: refused" 1 ""      MSOC_ANDROID_OUT=$X/b LAUNCH_FW=$X/fw_trusty.conf MSOC_TRUSTY_HALS_OUT=$X/th
    if [ -e $X/f/product ]; then
      launch "set without the Trusty driver: its own product directory" 0 $X/f/product MSOC_ANDROID_OUT=$X/f LAUNCH_FW=$X/fw_test_sp.conf MSOC_TRUSTY_HALS_OUT=$X/th
    fi
  fi
fi

echo "RESULT $([ $fail -eq 0 ] && echo PASS || echo FAIL)"
exit $fail
