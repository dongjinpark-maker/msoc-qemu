#!/bin/bash
# Load a module on the running device and run its test program (S2).
#
# Usage: scripts/ko_test.sh [name]           default: msoc_test
#   The .ko files of the module and of the modules it depends on (module.conf: DEPENDS, KO)
#   and build/apps/<name> are pushed to /data/local/tmp/msoc. The modules are loaded in
#   order, the program runs, the modules are removed again in reverse order.
#   A module that is already loaded is used as it is and stays loaded. With KEEP=1 in its
#   module.conf nothing is removed at all: a driver that is not made to be unloaded
#   (modules/trusty). A dependency with KEEP=1 that this run loaded stays loaded as well
#   (modules/esca under modules/msoc_esca_test).
#   Exit status 0 if the program reports RESULT PASS and every load and unload worked.
#
# Needs a userdebug device (root through "su"). /data is recreated with the device, so the
# files are pushed every time.
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
N=${1:-msoc_test}
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
D=/data/local/tmp/msoc
APP=$ROOT/build/apps/$N
fail=0
T=$(mktemp)
trap 'rm -f $T' EXIT
step() { if [ "$1" -eq 0 ]; then echo "PASS  $2"; else echo "FAIL  $2"; fail=1; fi; }

conf() {   # module name, variable: value from its module.conf, empty if not set
  ( DEPENDS=; KO=; KEEP=; INTREE_SRC=; EXT_SRC=; MAKE_ARGS=; KCFLAGS=
    [ -f $ROOT/modules/$1/module.conf ] && . $ROOT/modules/$1/module.conf
    eval "echo \$$2" )
}
kos=()     # .ko files in load order: dependencies first
stay=" "   # .ko files of a module whose own module.conf says KEEP: never removed
collect() {
  local n=$1 d k own
  for d in $(conf $n DEPENDS); do collect $d; done
  own=$(conf $n KO); [ -n "$own" ] || own=$n
  for k in $own; do
    kos+=($ROOT/build/modules/$n/$k.ko)
    [ -n "$(conf $n KEEP)" ] && stay="$stay$ROOT/build/modules/$n/$k.ko "
  done
}
collect $N
for f in "${kos[@]}" $APP; do
  [ -f $f ] || { echo "missing $f: run scripts/ko_build.sh and scripts/app_build.sh" >&2; exit 1; }
done
modname() { basename $1 .ko | tr - _; }

echo "kernel: $(timeout 20 $ADB shell uname -r | tr -d '\r')"
echo "module: $(modinfo -F vermagic ${kos[-1]})"

timeout 30 $ADB shell "mkdir -p $D" && timeout 60 $ADB push "${kos[@]}" $APP $D/ > /dev/null 2>&1
step $? "push to $D"
KEEP=$(conf $N KEEP)
if [ -z "$KEEP" ]; then
  for (( i=${#kos[@]}-1; i>=0; i-- )); do      # left over from an earlier run, if not in use
    case "$stay" in *" ${kos[i]} "*) continue ;; esac
    timeout 30 $ADB shell "su 0 rmmod $(modname ${kos[i]})" > /dev/null 2>&1
  done
fi
timeout 30 $ADB shell "su 0 dmesg -c" > /dev/null 2>&1

mine=()    # modules this run loaded, to be removed afterwards
for k in "${kos[@]}"; do
  if timeout 20 $ADB shell "su 0 grep -q '^$(modname $k) ' /proc/modules"; then
    echo "PASS  $(basename $k) is already loaded"
    continue
  fi
  out=$(timeout 60 $ADB shell "su 0 insmod $D/$(basename $k)" 2>&1); rc=$?
  [ -n "$out" ] && echo "        $out"
  timeout 20 $ADB shell "su 0 grep -q '^$(modname $k) ' /proc/modules"; step $(( rc | $? )) "insmod $(basename $k)"
  mine+=($k)
done

timeout 60 $ADB shell "chmod 755 $D/$N; su 0 $D/$N" 2>&1 | tr -d '\r' | tee $T | sed 's/^/        /'
grep -q "^RESULT PASS" $T; step $? "test program $N"

if [ -n "$KEEP" ]; then
  echo "      the modules stay loaded (module.conf: KEEP)"
else
  for (( i=${#mine[@]}-1; i>=0; i-- )); do
    m=$(modname ${mine[i]})
    case "$stay" in *" ${mine[i]} "*) echo "      $m stays loaded (its module.conf: KEEP)"; continue ;; esac
    timeout 20 $ADB shell "su 0 grep -q '^$m ' /proc/modules" || continue     # was never loaded
    timeout 30 $ADB shell "su 0 rmmod $m"; step $? "rmmod $m"
  done
fi
echo "kernel log:"
pat=$(for k in "${kos[@]}"; do modname $k; done | paste -sd'|')
timeout 30 $ADB shell "su 0 dmesg" 2>/dev/null | tr -d '\r' | grep -i -E "$pat|FF-A|taint" | sed 's/^/        /' | cut -c1-200

[ $fail = 0 ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $fail
