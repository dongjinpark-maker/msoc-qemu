#!/bin/bash
# Fetch the CTS runner and the given modules (default: CtsKeystoreTestCases) into build/cts,
# reading only those parts of the official archive (29.5 GiB as a whole).
# Usage: scripts/cts_fetch.sh [module...]
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
URL=${CTS_URL:-https://dl.google.com/dl/android/cts/android-cts-17_r3-linux_x86-arm.zip}
MODS=$(IFS='|'; echo "${*:-CtsKeystoreTestCases}")
mkdir -p "$ROOT/build/cts"
python3 -I "$ROOT/scripts/zip_remote.py" get "$URL" "$ROOT/build/cts" \
  "android-cts/(tools/[^/]+|testcases/($MODS)/.+)"
du -sh "$ROOT/build/cts"
