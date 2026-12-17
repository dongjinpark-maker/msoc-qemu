#!/bin/bash
# Factory provisioning of KeyMint attestation on the running device, with the AOSP tools of the
# Android 17 release and the AOSP test keybox
# (system/core/trusty/keymaster/set_attestation_key/keymaster_soft_attestation_keys.xml: the
# software attestation keys and chains of AOSP, public test keys, not a product's).
#
#   TEE configuration (KeyMint in the TEE): scripts/attestation_tools_build.sh
#     trusty_keymaster_set_attestation_ids   attestation IDs from the device's properties (brand,
#                                            device, product, serial, manufacturer, model) and
#                                            the IMEI of the telephony service
#     trusty_keymaster_set_attestation_key   the keybox
#   security VM configuration (KeyMint in the VM): scripts/security_vm_android_build.sh
#     keymint_provisioning_tool set-attestation-keys   the keybox, through the VM's IProvisioning
#     (the attestation IDs come from the system_ext KeyMint HAL at every boot, as Android 17's
#     security VM is configured: KEYMINT_PROVISIONING_VIA_HAL)
#
# Provisioning lives in KeyMint's secure storage (RPMB): once per device (in the VM a second run
# would append the certificates again, so the script marks it done); a device created
# again (scripts/s1_launch.sh) starts empty. Attestation IDs can be set once (IDs first, then the
# keys: the key tool ends by setting placeholder IDs, refused when the real ones are there); the
# script says when they are there already. The first provisioning needs a reboot in both
# configurations (the script says so): the TEE's TA reads the IDs when it starts, and the TA keeps
# the certificate chain it read for the first attestation but reads the key each time. A device
# that attested before would sign with the new key under the old chain (the EC key of the keybox
# is not the one of KeyMint's software fallback). The
# IMEI comes from `cmd phone get-imei`, as the KeyMint VTS reads it; empty when telephony has none.
#
# Usage: scripts/attestation_provision.sh
set -uo pipefail
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)
ADB="$ROOT/cf/arm64/bin/adb -s 127.0.0.1:6620"
T=$ROOT/build/attestation-tools
SVM=$ROOT/build/security-vm-android
D=/data/local/tmp/attestation
sh0() { $ADB shell su 0 "$@" 2>&1 | tr -d '\r'; }

$ADB get-state > /dev/null 2>&1 || $ROOT/cf/arm64/bin/adb connect 127.0.0.1:6620 > /dev/null 2>&1
[ "$(sh0 getprop sys.boot_completed)" = 1 ] || { echo "device not booted" >&2; exit 2; }
if [ "$(sh0 getprop trusty.security_vm.keymint.enabled)" = 1 ]; then cfg=vm; else cfg=tee; fi
echo "configuration: $cfg"
sh0 mkdir -p $D
$ADB push -q $T/keymaster_soft_attestation_keys.xml $D/ || exit 1

fail=0
if [ $cfg = tee ]; then
  $ADB push -q $T/trusty_keymaster_set_attestation_ids $T/trusty_keymaster_set_attestation_key $D/ || exit 1
  sh0 chmod 755 $D/trusty_keymaster_set_attestation_ids $D/trusty_keymaster_set_attestation_key
  out=$(sh0 $D/trusty_keymaster_set_attestation_ids); rc=$?
  echo "$out" | tail -12
  [ $rc = 0 ] && reboot_note=1
  if [ $rc != 0 ]; then
    # KM_ERROR_INVALID_ARGUMENT (-38) is the TA's answer when IDs are already provisioned
    echo "$out" | grep -q "SET_ATTESTATION_IDS.* failed: -38" && echo "(attestation IDs were provisioned before)" || fail=1
  fi
  # after the keys this tool also sets placeholder IDs ("trusty"); the TA takes IDs once, so with
  # the real ones set above that last step fails, as it should
  out=$(sh0 $D/trusty_keymaster_set_attestation_key $D/keymaster_soft_attestation_keys.xml)
  echo "$out"
  [ "$(echo "$out" | grep -c 'Cmd 0x8000 done')" = 2 ] || fail=1          # rsa and ecdsa keys
  echo "$out" | grep -v '^provision_ids failed' | grep -q -i 'fail' && fail=1
else
  $ADB push -q $SVM/keymint_provisioning_tool $D/ || exit 1
  sh0 chmod 755 $D/keymint_provisioning_tool
  # IProvisioning has no way to clear a certificate chain: a second run appends the certificates
  # again (the TA keeps at most 3 and then refuses), so only once per device; the mark is on /data,
  # which a new device does not have either
  if [ "$(sh0 ls $D/vm_keys_provisioned 2>/dev/null)" = $D/vm_keys_provisioned ]; then
    echo "(attestation keys were provisioned before)"
  elif sh0 $D/keymint_provisioning_tool set-attestation-keys $D/keymaster_soft_attestation_keys.xml; then
    sh0 touch $D/vm_keys_provisioned
    echo "attestation keys and certificate chains provisioned"
    reboot_note=1
  else
    fail=1
  fi
  # the IDs are not in IProvisioning's storage (get-attestation-ids reads that and shows them
  # empty): the system_ext HAL gives them to the TA at every boot
  echo "attestation IDs: from the system_ext KeyMint HAL at boot (KEYMINT_PROVISIONING_VIA_HAL)"
fi
echo
[ -n "${reboot_note:-}" ] && echo "provisioned: reboot the device (adb reboot), the TA keeps the IDs and certificate chains it has read"
[ $fail = 0 ] && echo "RESULT PASS" || echo "RESULT FAIL"
exit $fail
