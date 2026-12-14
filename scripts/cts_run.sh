#!/bin/bash
# Run one CTS module on the running device with plain Tradefed (after scripts/cts_fetch.sh and
# scripts/s1_adb_connect.sh). Results: build/cts/android-cts/results/<time>/test_result.xml
# Usage: scripts/cts_run.sh [module] [extra Tradefed options...]
#   scripts/cts_run.sh                                      # CtsKeystoreTestCases, about 1 hour
#   scripts/cts_run.sh CtsKeystoreTestCases --collect-tests-only
#   scripts/cts_run.sh CtsKeystoreTestCases -t android.keystore.cts.CipherTest
# Not the script of the archive (tools/cts-tradefed): that one starts the ATS console with a
# 24 GB heap and a downloader. This host has 16 GB and the guest takes 4.
#  - DISABLE_CLEARCUT=1: Tradefed sends anonymous usage statistics to Google otherwise.
#  - Tradefed calls the old "aapt"; the host package has aapt2 only, so a wrapper stands in.
#  - Device information, preconditions and status checks need files of the whole archive and
#    are skipped, so this is the result of one module and not a CTS report for the device.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CTS=$ROOT/build/cts
T=$CTS/android-cts/tools
MOD=${1:-CtsKeystoreTestCases}; [ $# -gt 0 ] && shift
[ -f "$T/tradefed.jar" ] && [ -d "$CTS/android-cts/testcases/$MOD" ] || {
  echo "missing $MOD or the runner in build/cts: run scripts/cts_fetch.sh $MOD" >&2; exit 1; }
mkdir -p "$CTS/bin" "$CTS/tmp"
cat > "$CTS/bin/aapt" <<'AAPT'
#!/bin/sh
if [ "$1" = dump ] && [ "$2" = xmltree ] && [ $# -eq 4 ]; then exec aapt2 dump xmltree "$3" --file "$4"; fi
exec aapt2 "$@"
AAPT
chmod +x "$CTS/bin/aapt"
export PATH=$CTS/bin:$ROOT/cf/arm64/bin:$PATH
export DISABLE_CLEARCUT=1
CP=$T/tradefed.jar
for j in "$T"/*.jar; do case $j in */tradefed.jar|*/ats_*) ;; *) CP=$CP:$j ;; esac; done
cd "$CTS/tmp"
exec java -Xmx3g -Djava.io.tmpdir="$CTS/tmp" -cp "$CP" -DCTS_ROOT="$CTS" \
  com.android.compatibility.common.tradefed.command.CompatibilityConsole run commandAndExit \
  cts -m "$MOD" -s 127.0.0.1:6620 --abi arm64-v8a --skip-preconditions --skip-device-info \
  --skip-all-system-status-check --disable-reboot "$@"
