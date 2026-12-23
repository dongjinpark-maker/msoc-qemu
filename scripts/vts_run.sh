#!/bin/bash
# Run the VTS tests of scripts/vts_build.sh on the running device (adb 127.0.0.1:6620), as root
# from /data/local/tmp/vts, as Tradefed's VTS runs them; print each test's summary.
# Usage: scripts/vts_run.sh [test...]   (default: all in build/vts)
#   output of each test: build/vts/results/<test>.txt
#   VTS_TIMEOUT: seconds per test (default 3600; the KeyMint test takes hours in the security VM
#   configuration), VTS_ARGS: arguments for the test (e.g. --gtest_filter=...)
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
V=$ROOT/build/vts
D=/data/local/tmp/vts
tests=("$@")
[ ${#tests[@]} -gt 0 ] || tests=($(cd $V && ls -1 | grep -E '^(Vts|vts_)' ))
mkdir -p $V/results
$ADB shell "su 0 mkdir -p $D" || exit 2
for t in "${tests[@]}"; do
  $ADB push -q $V/$t $D/$t > /dev/null && $ADB shell "su 0 chmod 755 $D/$t" || { echo "$t: cannot push"; continue; }
  timeout ${VTS_TIMEOUT:-3600} $ADB shell "su 0 $D/$t ${VTS_ARGS:-}" > $V/results/$t.txt 2>&1
  rc=$?
  case $t in
    *SecureClock*)   # rdroidtest (libtest-mimic): "test result: ok. N passed; M failed; K ignored"
      echo "$t (rc $rc): $(grep -a 'test result' $V/results/$t.txt | tail -1)" ;;
    *)               # gtest
      echo "$t (rc $rc): $(grep -a -E '^\[  PASSED  \]|^\[  FAILED  \].*tests?, listed|^\[  SKIPPED \] [0-9]' $V/results/$t.txt | tr '\n' ' ')" ;;
  esac
done
