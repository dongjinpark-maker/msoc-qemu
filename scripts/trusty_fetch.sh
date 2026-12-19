#!/bin/bash
# Fetch the Trusty source tree into src/trusty (S4).
#
# Usage: scripts/trusty_fetch.sh
#
# Does what "repo init -u https://android.googlesource.com/trusty/manifest -b main" and
# "repo sync -c --depth=1" do, with plain git, for the projects a generic-arm64 build needs:
#   - every project of the manifest is cloned shallow at the revision the manifest gives,
#     except the ones listed in SKIP (other devices, the Linux/emulator test environment);
#   - the two toolchain repositories hold many versions; only the version Trusty's
#     envsetup.sh selects is checked out (partial clone + sparse checkout).
#
# Revisions: the first run takes the manifest's revisions (mostly the "main" branch heads) and
# writes what it got to scripts/trusty.lock (path, repository, commit). Later runs check out
# the commits of that file, so a fresh tree matches the one that was tested.
# Since 2026-12-14 the lock holds the Android 17 release (tag android-17.0.0_r2) of every
# project that has that tag; the public Trusty manifest stopped in 2025-03. The Rust toolchain
# of that release is in its own repository (prebuilts/rust-toolchain/linux-x86).
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
TOP=$ROOT/src/trusty
LOCK=$ROOT/scripts/trusty.lock
BASE=https://android.googlesource.com
MANIFEST_URL="$BASE/trusty/manifest/+/refs/heads/main/default.xml?format=TEXT"

# toolchain versions: trusty/vendor/google/aosp/scripts/envsetup.sh
CLANG_VERSION=${TRUSTY_BUILD_CLANG_VERSION:-clang-r596125}
RUST_VERSION=${TRUSTY_BUILD_RUST_VERSION:-1.96.0}

# not needed for the secure-world image of generic-arm64
SKIP="prebuilts/android-emulator external/linux linux/common-modules/trusty
linux/common-modules/virtual-device trusty/device/arm/vexpress-a15
trusty/device/x86/generic-x86_64 trusty/device/nxp/imx7d trusty/hardware/nxp
trusty/device/desktop trusty/user/desktop tools/repohooks"

mkdir -p $TOP
cd $TOP

list() {    # path name revision, one project per line
  if [ -f $LOCK ]; then
    grep -v '^#' $LOCK
  else
    curl -fsS "$MANIFEST_URL" | base64 -d > $TOP/.manifest.xml
    python3 -I - $TOP/.manifest.xml <<'PY'
import sys
import xml.etree.ElementTree as ET
root = ET.parse(sys.argv[1]).getroot()
default = root.find("default").attrib.get("revision", "main")
for p in root.findall("project"):
    a = p.attrib
    print(a.get("path", a["name"]), a["name"], a.get("revision", default))
PY
  fi
}

fetch_one() {   # path name revision
  local path=$1 name=$2 rev=$3 sparse=""
  case "$path" in
    prebuilts/clang/host/linux-x86) sparse="$CLANG_VERSION" ;;
    prebuilts/rust)                 sparse="linux-x86/$RUST_VERSION" ;;
    prebuilts/rust-toolchain/linux-x86) sparse="$RUST_VERSION" ;;
  esac
  if [ ! -d $path/.git ]; then
    mkdir -p $path
    git -C $path init -q
    git -C $path remote add origin $BASE/$name
    if [ -n "$sparse" ]; then
      git -C $path config remote.origin.promisor true
      git -C $path config remote.origin.partialclonefilter blob:none
      git -C $path sparse-checkout set --cone "$sparse"
    fi
  fi
  # the version directory to check out can change with the lock (toolchain updates)
  if [ -n "$sparse" ] && [ "$(git -C $path sparse-checkout list 2>/dev/null)" != "$sparse" ]; then
    git -C $path sparse-checkout set --cone "$sparse"
  fi
  if [ "$(git -C $path rev-parse -q --verify HEAD 2>/dev/null)" != "$rev" ] || [ -z "$(ls $path | head -1)" ]; then
    git -C $path fetch -q --depth 1 ${sparse:+--filter=blob:none} origin "$rev"
    git -C $path checkout -q --detach FETCH_HEAD
  fi
  echo "$path $name $(git -C $path rev-parse HEAD)"
}

NEW=$(mktemp)
echo "# path  repository  commit   (written by scripts/trusty_fetch.sh)" > $NEW
list | while read -r path name rev; do
  case " $(echo $SKIP) " in *" $path "*) continue ;; esac
  fetch_one $path $name $rev | tee -a $NEW
done
[ -f $LOCK ] || cp $NEW $LOCK
rm -f $NEW

# the top-level files repo would link in (manifest <linkfile> elements)
# Android 17 Trusty expects the AOSP layout: LK in external/trusty/lk (the lock uses those paths)
ln -sfn external/trusty/lk/makefile makefile
ln -sfn trusty/vendor/google/aosp/lk_inc.mk lk_inc.mk

# Project additions for the msoc machine (S5, Hafnium at S-EL2):
#   - patches/trusty-<path with "-" for "/">/*.patch are applied to that project of the tree
#     (a file PROJECT in the directory gives the path instead, for a path with "-" in a name)
#   - the msoc project file is linked next to Trusty's own generic-arm64 projects
# How many of a project's patches, in order, its tree has. A later patch may change lines of an
# earlier one, which then no longer reverses on the tree as it is: each patch is tried on a copy
# of the files the patches touch, with the later ones taken out first.
applied_count() {   # <project directory> <patch>...
  local dir=$1; shift
  local ps=("$@") n=$# tmp k i f
  tmp=$(mktemp -d)
  for f in $(grep -h -E '^(\+\+\+ b|--- a)/' "${ps[@]}" | sed -E 's|^.{6}||; s|\t.*||' | sort -u); do
    [ -e "$dir/$f" ] && { mkdir -p "$tmp/$(dirname "$f")"; cp "$dir/$f" "$tmp/$f"; }
  done
  k=$n
  for ((i = n - 1; i >= 0; i--)); do
    if (cd "$tmp" && git apply --reverse "${ps[i]}" 2> /dev/null); then
      :
    elif [ $k -eq $((i + 1)) ]; then
      k=$i
    else
      rm -rf "${tmp:?}"
      echo "$dir: $(basename "${ps[i]}") is not applied, a later patch is" >&2
      return 1
    fi
  done
  rm -rf "${tmp:?}"
  echo $k
}
for d in $ROOT/patches/trusty-*; do
  [ -d "$d" ] || continue
  proj=$(basename "$d"); proj=${proj#trusty-}; proj=${proj//-//}
  [ -f "$d/PROJECT" ] && proj=$(head -1 "$d/PROJECT")
  ps=("$d"/*.patch)
  [ -e "${ps[0]}" ] || continue
  have=$(applied_count "$TOP/$proj" "${ps[@]}")
  for i in "${!ps[@]}"; do
    if [ $i -lt $have ]; then
      echo "  already applied to $proj: $(basename "${ps[i]}")"
    else
      git -C "$TOP/$proj" apply "${ps[i]}"
      echo "  applied to $proj: $(basename "${ps[i]}")"
    fi
  done
done
PROJ_DIR=$TOP/trusty/device/arm/generic-arm64/project
for f in $ROOT/trusty/project/*.mk; do
  ln -sfn "$(realpath --relative-to="$PROJ_DIR" "$f")" "$PROJ_DIR/$(basename "$f")"
  echo "  linked: $(basename "$f")"
done
du -sh $TOP | cut -f1
