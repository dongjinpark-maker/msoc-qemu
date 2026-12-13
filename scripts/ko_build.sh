#!/bin/bash
# Build kernel modules of modules/<name>/ for the prebuilt GKI kernel of the device (S2).
#
# Usage: scripts/ko_build.sh [name ...]      default: every directory under modules/
#   -> build/modules/<name>/<name>.ko
#
# The modules are built out of tree against src/kernel (scripts/kernel_fetch.sh): the kernel
# source at the running kernel's commit, the same clang, the build's own .config and its
# symbol versions (vmlinux.symvers), so that vermagic, CRCs and CFI match the kernel in the
# Cuttlefish image. The kernel itself is not rebuilt.
#
# First run: prepares the kernel build directory (build/kernel, a few minutes).
#
# A module directory may hold a module.conf (shell variables):
#   INTREE_SRC=<dir of the kernel tree>   build that directory of src/kernel/common as vendor
#                                         modules instead of sources in the module directory
#                                         (a driver the GKI configuration leaves out)
#   EXT_SRC=<dir under src/kernel>        the same for a module source that was fetched on its
#                                         own (scripts/kernel_fetch.sh), e.g. Trusty's driver
#   MAKE_ARGS="CONFIG_X=m ..."            what the in-tree makefile needs to select the objects
#   KCFLAGS="-DCONFIG_X_MODULE=1 ..."     the same options for the C code and headers
#   DEPENDS="<name> ..."                  modules of this directory tree it uses: built first,
#                                         their exported symbols and KCFLAGS are passed on
#   KO="<file> ..."                       .ko files in load order (default: <name>)
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
K=$ROOT/src/kernel
O=$ROOT/build/kernel
HL=$K/hostlibs/root/usr
# "uname -r" of the kernel in the Cuttlefish image. A module loads only if its vermagic
# carries exactly this string.
KREL=6.18.32-android17-5-g7db742ad9d16-ab16041044-4k
TOOLS=$ROOT/build/kernel-tools
[ -f $K/common/Makefile ] && [ -f $K/artifacts/vmlinux.symvers ] || { echo "run scripts/kernel_fetch.sh first" >&2; exit 1; }

# Host side of the configuration. Kconfig asks the build host for tool versions and changes
# options when the answer differs from the original build. Two tools of that build are not
# on this host:
#   pahole  only its version is asked for here (BTF of a module is skipped without vmlinux),
#           so a stand-in answers with the version the kernel was configured with;
#   rustc   CONFIG_RUST=y cannot be kept without the Rust toolchain. It is given as empty on
#           the make command line, which keeps the build from entering rust/; see below for
#           the check that nothing else in the configuration moved.
mkdir -p $TOOLS $O
PAHOLE_V=$(sed -n 's/^CONFIG_PAHOLE_VERSION=\([0-9]\)\([0-9]*\)$/v\1.\2/p' $K/artifacts/kernel_aarch64_dot_config)
printf '#!/bin/sh\n# stand-in: answers the version question of scripts/pahole-version.sh\necho %s\n' "$PAHOLE_V" > $TOOLS/pahole
chmod +x $TOOLS/pahole
export PATH=$K/clang/clang-r584948c/bin:$TOOLS:$PATH

MAKE=(make -C $K/common O=$O ARCH=arm64 LLVM=1 HOSTCC=gcc HOSTCXX=g++ CONFIG_RUST=
      "HOSTCFLAGS=-I$HL/include" "HOSTLDFLAGS=-L$HL/lib/x86_64-linux-gnu"
      "EXTRA_CFLAGS=-I$HL/include" -j"$(nproc)")

# The release string is  <version><localversion file><CONFIG_LOCALVERSION><git state>. The
# original build put "-android17-5-g<commit>-ab<build id>" in front of CONFIG_LOCALVERSION
# and had no git part: the same is done here with a localversion file in the build directory
# and by hiding the source tree's git repository from scripts/setlocalversion.
export GIT_DIR=$O/.no-git
if [ "$(cat $O/include/config/kernel.release 2>/dev/null)" != "$KREL" ] || [ ! -f $O/Module.symvers ]; then
  cp $K/artifacts/kernel_aarch64_dot_config $O/.config
  kver=$(make -s -C $K/common kernelversion)
  cfg_local=$(sed -n 's/^CONFIG_LOCALVERSION="\(.*\)"$/\1/p' $O/.config)
  mid=${KREL#$kver}; echo "${mid%$cfg_local}" > $O/localversion
  "${MAKE[@]}" olddefconfig
  # what Kconfig changed against the kernel's own configuration
  diff <(grep -E '^CONFIG_' $K/artifacts/kernel_aarch64_dot_config | sort) \
       <(grep -E '^CONFIG_' $O/.config | sort) > $O/config.diff || true
  echo "configuration differences against the running kernel: $(grep -c '^[<>]' $O/config.diff || true) lines (build/kernel/config.diff)"
  "${MAKE[@]}" modules_prepare
  # modpost wants the list of GKI modules whose exports are protected
  # (CONFIG_MODULE_SIG_PROTECT_LIST). The kernel build generates it; here it is the list of
  # the GKI modules of that build, which is enough for a module that is not one of them.
  sed 's|.*/||; s|\.ko$||' $K/artifacts/system_dlkm.modules.load > $O/protected_module_names_list
  cp $K/artifacts/vmlinux.symvers $O/Module.symvers
  [ "$(cat $O/include/config/kernel.release)" = "$KREL" ] || { echo "kernel release is $(cat $O/include/config/kernel.release), wanted $KREL" >&2; exit 1; }
fi

conf() {   # module name, variable: value from its module.conf, empty if not set
  ( INTREE_SRC=; EXT_SRC=; MAKE_ARGS=; KCFLAGS=; DEPENDS=; KO=
    [ -f $ROOT/modules/$1/module.conf ] && . $ROOT/modules/$1/module.conf
    eval "echo \$$2" )
}

built=" "
build_one() {
  local n=$1 d out src symvers= cflags
  case "$built" in *" $n "*) return ;; esac
  [ -d $ROOT/modules/$n ] || { echo "no module directory modules/$n" >&2; exit 1; }
  cflags=$(conf $n KCFLAGS)
  for d in $(conf $n DEPENDS); do
    build_one $d
    symvers="$symvers $ROOT/build/modules/$d/Module.symvers"
    cflags="$cflags $(conf $d KCFLAGS)"
  done
  out=$ROOT/build/modules/$n
  src=$ROOT/modules/$n
  [ -n "$(conf $n INTREE_SRC)" ] && src=$K/common/$(conf $n INTREE_SRC)
  [ -n "$(conf $n EXT_SRC)" ] && src=$K/$(conf $n EXT_SRC)
  [ -d $src ] || { echo "no source directory $src: run scripts/kernel_fetch.sh" >&2; exit 1; }
  mkdir -p $out
  echo "== $n"
  "${MAKE[@]}" M=$src MO=$out $(conf $n MAKE_ARGS) "KCFLAGS=$cflags" "KBUILD_EXTRA_SYMBOLS=$symvers" modules
  ls -la $out/*.ko | awk '{print $5, $9}'
  modinfo -F vermagic $(ls $out/*.ko | head -1)
  built="$built$n "
}

names=("$@"); [ ${#names[@]} -eq 0 ] && names=($(ls $ROOT/modules))
for n in "${names[@]}"; do build_one $n; done
