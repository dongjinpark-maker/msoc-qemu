#!/bin/bash
# Build the ESCA firmware of the always-on sub-systems (subsys/esca): one image for the PHY
# layer (APM0) and one for the APP layer (ASM), from the same source.
#
# Usage: scripts/esca_fw_build.sh
#   ESCA_OUT=<dir>    output directory (default build/esca): esca_phy0.bin, esca_app.bin,
#                     and the .elf and .map of each
#   CLANG_BIN=<dir>   directory of clang, ld.lld and llvm-objcopy with a Cortex-M target
#                     (default: the prebuilt clang of the Trusty tree)
# An image starts with the vector table and is loaded to the start of its SRAM. The build also
# checks that the 64-bit kernel sees the shared structures the way the firmware lays them out.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
B=${CLANG_BIN:-$(ls -d $ROOT/src/trusty/prebuilts/clang/host/linux-x86/clang-r*/bin | tail -1)}
OUT=${ESCA_OUT:-$ROOT/build/esca}
S=$ROOT/subsys/esca
INC="-I$S -I$ROOT/modules/esca/include"
CFLAGS="--target=arm-none-eabi -mcpu=cortex-m55 -mthumb -mfloat-abi=soft -std=gnu11 -Os -g
  -ffreestanding -fno-builtin -fno-pic -fcommon -ffunction-sections -fdata-sections
  -Wall -Wextra -Werror -Wno-visibility -Wno-initializer-overrides -Wno-unused-parameter
  -Wno-date-time -Wno-builtin-macro-redefined"
mkdir -p $OUT

$B/clang --target=aarch64-linux-gnu -std=gnu11 -fsyntax-only -Wno-visibility $INC \
  $S/layout_check_kernel.c

for layer in phy0:ESCA_LAYER_PHY app:ESCA_LAYER_APP; do
  n=${layer%%:*}; d=${layer##*:}
  O=$OUT/obj-$n
  mkdir -p $O
  objs=
  for f in startup.S main.c ipc.c framework.c plat.c lib.c; do
    $B/clang $CFLAGS -D$d $INC -c -o $O/${f%.*}.o $S/$f
    objs="$objs $O/${f%.*}.o"
  done
  $B/clang --target=arm-none-eabi -E -P -x c -D$d $INC -o $O/esca.ld $S/esca.ld.S
  $B/ld.lld --gc-sections -T $O/esca.ld -Map=$OUT/esca_$n.map -o $OUT/esca_$n.elf $objs
  $B/llvm-objcopy -O binary $OUT/esca_$n.elf $OUT/esca_$n.bin
  echo "esca_$n.bin: $(stat -c %s $OUT/esca_$n.bin) bytes," \
    "code and private data $($B/llvm-size -A $OUT/esca_$n.elf | awk '/^\.(vectors|text|data|bss|stack)/ {s += $2} END {print s}') bytes"
done
