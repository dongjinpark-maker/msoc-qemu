#!/bin/bash
# Build secilc, the SELinux CIL policy compiler, for the host from the Android 17 release sources
# (src/a17/external/selinux, scripts/keymint_hal_fetch.sh): libsepol with its CIL front end,
# linked statically into secilc as Android's own host build does (external/selinux/secilc).
# scripts/trusty_hals_build.sh uses it to precompile the policy of the configurations whose
# policy it changes, so that init does not compile it at every boot.
#
# Usage: scripts/secilc_build.sh   -> build/secilc/secilc
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
S=$ROOT/src/a17/external/selinux
B=$ROOT/build/secilc
[ -f $S/secilc/secilc.c ] || { echo "no $S: run scripts/keymint_hal_fetch.sh" >&2; exit 1; }
mkdir -p $B/obj
CFLAGS="-O2 -D_GNU_SOURCE -DHAVE_REALLOCARRAY -I$S/libsepol/include -I$S/libsepol/src -I$S/libsepol/cil/include -I$S/libsepol/cil/src -w"
FLEX=$ROOT/src/trusty/prebuilts/build-tools/linux-x86/bin/flex   # the one Soong uses
objs=()
# the CIL lexer is a flex source
[ $B/obj/cil_lexer.c -nt $S/libsepol/cil/src/cil_lexer.l ] || \
  $FLEX -o $B/obj/cil_lexer.c $S/libsepol/cil/src/cil_lexer.l
for c in $S/libsepol/src/*.c $S/libsepol/cil/src/*.c $B/obj/cil_lexer.c; do
  o=$B/obj/$(basename $(dirname $c))_$(basename ${c%.c}).o
  [ $o -nt $c ] || cc $CFLAGS -c -o $o $c
  objs+=($o)
done
ar rcs $B/libsepol.a "${objs[@]}"
cc -O2 -I$S/libsepol/include -o $B/secilc $S/secilc/secilc.c $B/libsepol.a
$B/secilc -V 2>/dev/null || true
ls -la $B/secilc
