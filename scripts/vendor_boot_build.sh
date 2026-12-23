#!/bin/bash
# Build a vendor_boot image that loads the project's modules at boot (first-stage init).
#
# Usage: scripts/vendor_boot_build.sh [module...]
#          default: every module of modules/ whose module.conf says AUTOLOAD=1
#        scripts/vendor_boot_build.sh --check [machine.conf [config.sh]]
#          is the built set usable now? (scripts/s1_launch.sh asks this)
#            exit 0  yes: complete, made from what is there now, firmware as it needs
#            exit 2  not for this firmware (reason on stdout): use the stock images
#            exit 1  out of date or incomplete (reason on stderr): build again
#        scripts/vendor_boot_build.sh --compare-vbmeta <stock vbmeta> <new vbmeta>
#          the check of step 5 alone (scripts/vendor_boot_test.sh uses it)
#   MSOC_ANDROID_OUT=<dir>  output directory in place of build/android (tests)
#
# Output (build/android/):
#   vendor_boot.img   the stock image of cf/arm64 plus one more vendor ramdisk fragment
#                     (boot image v4, type dlkm, name "msoc_dlkm") with
#                       lib/modules/<the .ko files>
#                       lib/modules/modules.load, modules.dep   the stock lists + these modules
#                       first_stage_ramdisk/system/etc/fstab.msoc.ufs   the fstab for wrapped keys
#                                                     (scripts/fstab_ufs.sh; used when
#                                                     scripts/s1_launch.sh selects it)
#                     The bootloader hands every fragment to the kernel, the kernel unpacks
#                     them in order, so the two lists of the fragment replace the stock ones.
#                     First-stage init loads what modules.load names, in that order.
#   vbmeta.img        the stock vbmeta with the hash of the new vendor_boot, signed again with
#                     the AVB test key (src/avb/test/data), the key the stock image is signed
#                     with and the bootloader trusts
#   product/          cf/arm64 as links, with these two images in place of the stock ones:
#                     the product directory scripts/s1_launch.sh gives to cvd. (cvd 1.57.15
#                     refuses --vendor_boot_image unless a kernel and an initramfs are given
#                     as well, so the images are not passed as flags.)
#   autoload.conf     what the image holds, which firmware it needs (AUTOLOAD_NEEDS of the
#                     module.conf files), which keys the UFS driver takes, the hashes of the
#                     two images
#   inputs.txt        what the set was made from: module selection and configuration, hashes
#                     of the stock images, the key, this script and the .ko files. --check
#                     makes the list again and compares.
# The set is put together in build/android.new.<pid> and takes the place of build/android in
# one rename, after it passed --check: a build that stops half way leaves the old set.
#
# Load order: DEPENDS first, then the KO list of module.conf, as in scripts/ko_test.sh. In
# modules.dep a module depends on the modules before it in its own chain (the modules of its
# DEPENDS, then the ones before it in its KO list), so the order of a driver's parts holds
# whichever way init walks the list, and a driver does not wait for an unrelated one.
#
# The stock images in cf/ are not changed. A running device keeps the image it was created
# with (cvd copies the partitions into the device's disk): after scripts/ko_build.sh run this
# script again, then stop the device and launch again (scripts/s1_stop.sh, scripts/s1_launch.sh).
set -euo pipefail
umask 022
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
CF=$ROOT/cf/arm64
OUT=${MSOC_ANDROID_OUT:-$ROOT/build/android}
KEY=$ROOT/src/avb/test/data/testkey_rsa4096.pem
FRAG_NAME=msoc_dlkm
FSTAB=first_stage_ramdisk/system/etc/fstab.cf.f2fs.hctr2     # of the stock vendor ramdisk

VBMETA_SIZE=65536      # what cvd pads a vbmeta image to
die() { echo "$*" >&2; exit 1; }

mode=build
case "${1:-}" in
  --check)
    mode=check; shift
    MCONF=${1:-$ROOT/build/msoc/machine.conf}
    WCONF=${2:-$ROOT/scripts/qemu-wrap/config.sh} ;;
  --compare-vbmeta)
    mode=compare; shift
    [ $# -eq 2 ] || die "usage: $0 --compare-vbmeta <stock vbmeta> <new vbmeta>" ;;
  -*) die "usage: $0 [module...] | --check [machine.conf [config.sh]] | --compare-vbmeta <stock> <new>" ;;
esac

W=$(mktemp -d)
S=""
trap 'rm -rf "$W"; [ -z "$S" ] || rm -rf "$S"' EXIT

conf() {   # module name, variable: value from its module.conf, empty if not set
  ( DEPENDS=; KO=; KEEP=; AUTOLOAD=; AUTOLOAD_NEEDS=; INTREE_SRC=; EXT_SRC=; MAKE_ARGS=; KCFLAGS=
    [ -f $ROOT/modules/$1/module.conf ] && . $ROOT/modules/$1/module.conf
    eval "echo \$$2" )
}
canon() { basename "$1" .ko | tr - _; }   # the name the kernel knows a module by

# resolve [module...]: the modules to load and everything that follows from their module.conf
#   mods       the modules asked for            selection  default | explicit
#   kos        .ko names in load order, each once
#   kopath[k]  where k is built                 kodeps[k]  the .ko names k comes after
#   needs      AUTOLOAD_NEEDS of all of them    cfg        the configuration read, as text
resolve() {
  mods=("$@"); selection=explicit
  if [ ${#mods[@]} -eq 0 ]; then
    selection=default
    local d n
    for d in $ROOT/modules/*/; do
      n=$(basename $d)
      [ "$(conf $n AUTOLOAD)" = "1" ] && mods+=($n)
    done
  fi
  [ ${#mods[@]} -gt 0 ] || die "no module to load at boot (module.conf: AUTOLOAD=1)"
  kos=(); seen=" "; needs=""; cfg=""
  unset kopath kodeps chain names
  declare -gA kopath kodeps chain names
  local n
  for n in "${mods[@]}"; do collect $n; done
  needs=$(echo $needs | tr ' ' '\n' | sort -u | paste -sd' ')
}
collect() {
  local n=$1 d k own c=""
  case "$seen" in *" $n "*) return ;; esac
  seen="$seen$n "
  [ -d $ROOT/modules/$n ] || die "no modules/$n"
  for d in $(conf $n DEPENDS); do
    collect $d
    for k in ${chain[$d]:-}; do case " $c " in *" $k "*) ;; *) c="$c $k" ;; esac; done
  done
  own=$(conf $n KO); [ -n "$own" ] || own=$n
  for k in $own; do
    k=$k.ko
    [ -z "${names[$(canon $k)]:-}" ] || die "$k of modules/$n: modules/${names[$(canon $k)]} has a module of that name"
    names[$(canon $k)]=$n
    kopath[$k]=$ROOT/build/modules/$n/$k
    kodeps[$k]=$c
    kos+=($k)
    c="$c $k"
  done
  chain[$n]=$c
  needs="$needs $(conf $n AUTOLOAD_NEEDS)"
  cfg+="module $n: DEPENDS=($(conf $n DEPENDS)) KO=($own) AUTOLOAD_NEEDS=($(conf $n AUTOLOAD_NEEDS))"$'\n'
}

# What a set is made from, as text. A file that is missing shows as the error line of sha256sum.
inputs() {
  local k
  echo "selection: $selection (${mods[*]})"
  printf '%s' "$cfg"
  echo "cf/arm64 entries: $(ls $CF | paste -sd' ')"
  ( cd $ROOT && sha256sum cf/arm64/vendor_boot.img ${KEY#$ROOT/} \
      scripts/vendor_boot_build.sh scripts/fstab_ufs.sh $(for k in "${kos[@]}"; do echo ${kopath[$k]#$ROOT/}; done) 2>&1 ) || true
  # cvd pads the vbmeta images of the directory it is started with to 64 KiB, in place, the
  # first time it uses them. The padding is not part of what the set is made from.
  echo "$(python3 -c 'import sys, hashlib; print(hashlib.sha256(open(sys.argv[1], "rb").read().rstrip(b"\0")).hexdigest())' \
      $CF/vbmeta.img 2>&1 | tail -1)  cf/arm64/vbmeta.img (without padding)"
}

# avbtool info_image, one line per descriptor, sorted: descriptor order is not compared
norm() { $CF/bin/avbtool info_image --image $1 | awk '
  /^    [A-Z].* descriptor:$/ || /^    Prop:/ { if (d != "") print d; d = $0; next }
  /^      / { d = d " |" $0; next }
  /^Descriptors:/ { next }
  { if (d != "") print d; d = ""; print }
  END { if (d != "") print d }' | sed 's/  */ /g' | LC_ALL=C sort; }

# compare_vbmeta <stock> <new>: 0 when the two differ in the size and digest of the vendor_boot
# hash descriptor and in nothing else (header fields, key, every other descriptor)
compare_vbmeta() {
  local a=$W/vb_stock.txt b=$W/vb_new.txt other
  local pat='Hash descriptor: .*\| Partition Name: vendor_boot \|'   # a line of norm, less its leading blank
  norm $1 > $a || { echo "cannot read $1" >&2; return 1; }
  norm $2 > $b || { echo "cannot read $2" >&2; return 1; }
  [ -s $a ] && [ -s $b ] || { echo "avbtool info_image gave nothing for $1 or $2" >&2; return 1; }
  other=$(diff $a $b | grep '^[<>]' | grep -Ev "^[<>]  $pat" || true)
  if [ -n "$other" ]; then
    echo "the new vbmeta differs from the stock one in more than the vendor_boot hash:" >&2
    echo "$other" >&2
    return 1
  fi
  if [ "$(grep -Ec "^ $pat" $a || true)" != 1 ] || [ "$(grep -Ec "^ $pat" $b || true)" != 1 ]; then
    echo "expected one vendor_boot hash descriptor in each vbmeta" >&2; return 1
  fi
  fields() { grep -E "^ $pat" $1 | sed 's/| Image Size: [0-9]* bytes //; s/| Digest: [0-9a-f]* //'; }
  if [ "$(fields $a)" != "$(fields $b)" ]; then
    echo "the vendor_boot hash descriptor differs in more than size and digest:" >&2
    grep -E "^ $pat" $a $b >&2; return 1
  fi
  if [ "$(grep -E "^ $pat" $a)" = "$(grep -E "^ $pat" $b)" ]; then
    echo "vendor_boot hash did not change" >&2; return 1
  fi
  return 0
}

# check: see --check above. Uses OUT, MCONF, WCONF.
check() {
  local why="" kv f d
  [ -f $OUT/autoload.conf ] || { echo "no $OUT/autoload.conf" >&2; return 1; }
  AUTOLOAD_SELECTION=; AUTOLOAD_MODULES=; AUTOLOAD_NEEDS=
  AUTOLOAD_VENDOR_BOOT_SHA256=; AUTOLOAD_VBMETA_SHA256=
  . $OUT/autoload.conf
  MACHINE_SELECT=virt
  [ ! -f $WCONF ] || . $WCONF
  [ "$MACHINE_SELECT" = "msoc" ] || why="MACHINE_SELECT is not msoc"
  for kv in $AUTOLOAD_NEEDS; do
    grep -qxF "$kv" $MCONF 2>/dev/null || why="${why:+$why, }the firmware is not built with $kv"
  done
  [ -z "$why" ] || { echo "$why"; return 2; }

  if [ -z "$AUTOLOAD_SELECTION" ] || [ ! -f $OUT/inputs.txt ]; then
    echo "$OUT was made by an older scripts/vendor_boot_build.sh" >&2; return 1
  fi
  if [ "$AUTOLOAD_SELECTION" = "default" ]; then resolve; else resolve $AUTOLOAD_MODULES; fi
  inputs > $W/inputs.txt
  if ! diff -q $OUT/inputs.txt $W/inputs.txt > /dev/null; then
    echo "changed since $OUT was built (< then, > now):" >&2
    diff $OUT/inputs.txt $W/inputs.txt | grep '^[<>]' >&2 || true
    return 1
  fi
  [ "$(sha256sum 2>/dev/null < $OUT/vendor_boot.img | cut -d' ' -f1)" = "$AUTOLOAD_VENDOR_BOOT_SHA256" ] \
    || { echo "$OUT/vendor_boot.img is not the image autoload.conf describes" >&2; return 1; }
  [ "$(sha256sum 2>/dev/null < $OUT/vbmeta.img | cut -d' ' -f1)" = "$AUTOLOAD_VBMETA_SHA256" ] \
    || { echo "$OUT/vbmeta.img is not the image autoload.conf describes" >&2; return 1; }
  for f in vendor_boot.img vbmeta.img; do
    [ "$(readlink -f $OUT/product/$f)" = "$(readlink -f $OUT/$f)" ] \
      || { echo "$OUT/product/$f does not point at $OUT/$f" >&2; return 1; }
  done
  for f in $CF/*; do
    d=$OUT/product/$(basename $f)
    [ -e $d ] || { echo "$d is missing or points nowhere" >&2; return 1; }
  done
  return 0
}

if [ $mode = compare ]; then
  compare_vbmeta "$1" "$2" && exit 0
  exit 1
fi
if [ $mode = check ]; then
  rc=0; check || rc=$?
  exit $rc
fi

# ---- build ----
resolve "$@"
for f in $(for k in "${kos[@]}"; do echo ${kopath[$k]}; done) $CF/vendor_boot.img $CF/vbmeta.img $KEY; do
  [ -f $f ] || die "missing $f (scripts/ko_build.sh, scripts/s0_fetch.sh, scripts/src_fetch.sh)"
done
mkdir -p $W/stock $W/frag/lib/modules

# 1. the stock image: its parts and the mkbootimg arguments that rebuild it. The module lists
#    are read the way the kernel leaves them: every fragment in order, later files win.
$CF/bin/unpack_bootimg --boot_img $CF/vendor_boot.img --out $W/unpacked --format=mkbootimg -0 > $W/args.bin \
  || die "unpack_bootimg failed on $CF/vendor_boot.img"
mapfile -d '' args < $W/args.bin
ls $W/unpacked/vendor_ramdisk[0-9][0-9] > /dev/null 2>&1 \
  || die "$CF/vendor_boot.img has no vendor ramdisk table (boot image v4 expected)"
: > $W/stock_files.txt
for f in $W/unpacked/vendor_ramdisk[0-9][0-9]; do
  $CF/bin/lz4 -dc $f > $W/stock.cpio 2>/dev/null \
    || die "$(basename $f) of the stock vendor_boot is not lz4: not handled"
  cpio -t --quiet < $W/stock.cpio | sed 's#^\./##' >> $W/stock_files.txt
  ( cd $W/stock && cpio -idu --quiet lib/modules/modules.load lib/modules/modules.dep $FSTAB < $W/stock.cpio )
done
odd=$(grep -E '(^|/)modules\.(load|dep)' $W/stock_files.txt | grep -vxE 'lib/modules/modules\.(load|dep)' || true)
[ -z "$odd" ] || die "the stock vendor ramdisk has module lists this script does not handle: $(echo $odd)"
[ -f $W/stock/lib/modules/modules.load ] && [ -f $W/stock/lib/modules/modules.dep ] \
  || die "the stock vendor ramdisk has no lib/modules/modules.load and modules.dep"

# 2. the fragment
cp $W/stock/lib/modules/modules.load $W/stock/lib/modules/modules.dep $W/frag/lib/modules/
while read -r l; do
  [ -z "$l" ] || [ -z "${names[$(canon "$l")]:-}" ] \
    || die "$(basename "$l") is already in the stock modules.load (modules/${names[$(canon "$l")]})"
done < $W/stock/lib/modules/modules.load
for k in "${kos[@]}"; do
  install -m 644 ${kopath[$k]} $W/frag/lib/modules/$k
  echo "$k" >> $W/frag/lib/modules/modules.load
  line="/lib/modules/$k:"
  for d in $(echo ${kodeps[$k]} | tr ' ' '\n' | tac); do line="$line /lib/modules/$d"; done
  echo "$line" >> $W/frag/lib/modules/modules.dep
done
[ -f $W/stock/$FSTAB ] || die "the stock vendor ramdisk has no $FSTAB"
mkdir -p $W/frag/$(dirname $FSTAB)
$ROOT/scripts/fstab_ufs.sh wrapped < $W/stock/$FSTAB > $W/frag/$(dirname $FSTAB)/fstab.msoc.ufs
find $W/frag -type d -exec chmod 755 {} +
find $W/frag -type f -exec chmod 644 {} +
find $W/frag -exec touch -h -d @0 {} +
( cd $W/frag && find . -mindepth 1 | LC_ALL=C sort | cpio -o -H newc -R 0:0 --quiet --reproducible ) > $W/frag.cpio
$CF/bin/lz4 -l -12 --favor-decSpeed -q -f $W/frag.cpio $W/frag.lz4

# 3. vendor_boot: the stock arguments, one fragment more; the footer as the stock one has it
#    (partition size, salt, hash algorithm, properties)
$CF/bin/mkbootimg "${args[@]}" --ramdisk_type dlkm --ramdisk_name $FRAG_NAME \
  --vendor_ramdisk_fragment $W/frag.lz4 --vendor_boot $W/vendor_boot.img
info=$($CF/bin/avbtool info_image --image $CF/vendor_boot.img)
psize=$(echo "$info" | awk '/^Image size:/ {print $3}')
salt=$(echo "$info" | awk '/Salt:/ {print $2; exit}')
halg=$(echo "$info" | awk '/Hash Algorithm:/ {print $3; exit}')
stock_digest=$(echo "$info" | awk '/Digest:/ {print $2; exit}')
props=()
while read -r p; do props+=(--prop "$p"); done \
  < <(echo "$info" | sed -n "s/^ *Prop: \(.*\) -> '\(.*\)'\$/\1:\2/p")
# a copy without the properties gives the descriptor to vbmeta: the stock vbmeta already
# carries them, and avbtool would put them in twice
cp $W/vendor_boot.img $W/vb_desc.img
$CF/bin/avbtool add_hash_footer --image $W/vb_desc.img --partition_name vendor_boot \
  --partition_size $psize --salt $salt --hash_algorithm $halg
$CF/bin/avbtool add_hash_footer --image $W/vendor_boot.img --partition_name vendor_boot \
  --partition_size $psize --salt $salt --hash_algorithm $halg "${props[@]}"
ninfo=$($CF/bin/avbtool info_image --image $W/vendor_boot.img)
digest=$(echo "$ninfo" | awk '/Digest:/ {print $2; exit}')
[ "$digest" = "$($CF/bin/avbtool info_image --image $W/vb_desc.img | awk '/Digest:/ {print $2; exit}')" ] \
  || die "the two footers of the new vendor_boot give different digests"
[ "$(echo "$info" | grep 'Prop:' | sort)" = "$(echo "$ninfo" | grep 'Prop:' | sort)" ] \
  || die "the footer of the new vendor_boot does not carry the properties of the stock one"
$CF/bin/avbtool verify_image --image $W/vendor_boot.img > /dev/null \
  || die "avbtool verify_image fails on the new vendor_boot"

# 4. vbmeta: every descriptor of the stock vbmeta, the vendor_boot hash from the new image
#    (avbtool keeps the last descriptor it sees for a partition name)
vinfo=$($CF/bin/avbtool info_image --image $CF/vbmeta.img)
$CF/bin/avbtool make_vbmeta_image --output $W/vbmeta.img \
  --key $KEY --algorithm "$(echo "$vinfo" | awk '/^Algorithm:/ {print $2}')" \
  --rollback_index "$(echo "$vinfo" | awk '/^Rollback Index:/ {print $3}')" \
  --flags "$(echo "$vinfo" | awk '/^Flags:/ {print $2; exit}')" \
  --include_descriptors_from_image $CF/vbmeta.img \
  --include_descriptors_from_image $W/vb_desc.img
# the size cvd would pad it to (see inputs), so that the file stays as it is built
truncate -s $VBMETA_SIZE $W/vbmeta.img

# 5. check before anything is put in place: the stock vbmeta and the new one differ in the
#    vendor_boot hash descriptor only, and that descriptor is the one of the new image
compare_vbmeta $CF/vbmeta.img $W/vbmeta.img || exit 1
vdigest=$(awk '/Partition Name: *vendor_boot$/ {f=1} f && /Digest:/ {print $2; f=0}' <<< "$($CF/bin/avbtool info_image --image $W/vbmeta.img)")
[ "$vdigest" = "$digest" ] \
  || die "the new vbmeta does not carry the digest of the new vendor_boot ($digest)"

# 6. the set, next to its place: images, the product directory cvd is pointed at (links to
#    everything of cf/arm64, these two images in place of the stock ones), the two records
S=$OUT.new.$$
rm -rf $S
mkdir -p $S/product
cp $W/vendor_boot.img $W/vbmeta.img $S/
for f in $CF/*; do
  case $(basename $f) in vendor_boot.img|vbmeta.img) ;; *) ln -s $f $S/product/ ;; esac
done
ln -s ../vendor_boot.img ../vbmeta.img $S/product/
inputs > $S/inputs.txt
fmp_keys=
[ -z "${kopath[ufs-exynos-core.ko]:-}" ] || fmp_keys=$(modinfo -F fmp_keys ${kopath[ufs-exynos-core.ko]})
cat > $S/autoload.conf <<EOF
# written by scripts/vendor_boot_build.sh: what vendor_boot.img of this directory loads at boot
AUTOLOAD_SELECTION=$selection
AUTOLOAD_MODULES="${mods[*]}"
AUTOLOAD_KO="${kos[*]}"
# settings of build/msoc/machine.conf this needs (--check compares)
AUTOLOAD_NEEDS="$needs"
# the keys the UFS driver takes, wrapped or raw (modules/ufs_exynos/module.conf)
AUTOLOAD_FMP_KEYS=$fmp_keys
# the two images of this directory (sha256 of the files): --check refuses a set that is mixed
AUTOLOAD_VENDOR_BOOT_SHA256=$(sha256sum < $S/vendor_boot.img | cut -d' ' -f1)
AUTOLOAD_VBMETA_SHA256=$(sha256sum < $S/vbmeta.img | cut -d' ' -f1)
# AVB digest of vendor_boot, as a device shows it in ro.boot.vbmeta.vendor_boot.digest:
# scripts/s1_smoke.sh tells by it which image a device was created with
AUTOLOAD_VENDOR_BOOT_DIGEST=$digest
AUTOLOAD_STOCK_VENDOR_BOOT_DIGEST=$stock_digest
EOF

# 7. the set has to pass the check the launch script runs (another firmware is not a fault
#    of the set); then it takes the place of the old one
rc=0
( OUT=$S; MCONF=$ROOT/build/msoc/machine.conf; WCONF=$ROOT/scripts/qemu-wrap/config.sh; check > /dev/null ) || rc=$?
[ $rc -eq 0 ] || [ $rc -eq 2 ] || die "the new set does not pass its own check; $OUT is left as it was"
rm -rf $OUT.old
[ ! -e $OUT ] || mv $OUT $OUT.old
mv $S $OUT
S=""
rm -rf $OUT.old

echo "modules at boot : ${kos[*]}"
echo "needs           : ${needs:-nothing}"
echo "keys of FMP     : ${fmp_keys:-no UFS driver}"
echo "fragment        : $FRAG_NAME, $(stat -c %s $W/frag.lz4) bytes ($(stat -c %s $W/frag.cpio) unpacked)"
echo "vendor_boot     : $(echo "$ninfo" | awk '/^Original image size:/ {print $4}') bytes of $psize (partition)"
echo "vendor_boot hash: $digest"
ls -la $OUT/vendor_boot.img $OUT/vbmeta.img $OUT/autoload.conf $OUT/inputs.txt
echo "product dir     : $OUT/product"
