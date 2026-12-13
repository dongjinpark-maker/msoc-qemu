#!/bin/bash
# Build the test programs of apps/<name>/ as static arm64 executables (S2).
#
# Usage: scripts/app_build.sh [name ...]     default: every directory under apps/
#   -> build/apps/<name>
#
# Static, with the host's cross compiler and its C library: the result needs nothing from the
# target's userspace, so the same file runs in the Android shell and on any arm64 Linux.
# Headers shared with a module of the same name are taken from modules/<name>/.
set -euo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
mkdir -p $ROOT/build/apps
names=("$@"); [ ${#names[@]} -eq 0 ] && names=($(ls $ROOT/apps))
for n in "${names[@]}"; do
  aarch64-linux-gnu-gcc -static -O2 -Wall -Wextra -I$ROOT/modules/$n \
    -o $ROOT/build/apps/$n $ROOT/apps/$n/*.c
  ls -la $ROOT/build/apps/$n | awk '{print $5, $9}'
done
