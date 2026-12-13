#!/bin/bash
# Connect adb to the running Cuttlefish device on this WSL2 host.
# Cuttlefish's own adb endpoint (127.0.0.1:6520) does not work for adb here because it
# needs kernel vhost-vsock; this starts the TCP->vsock proxy on 127.0.0.1:6620 instead.
# (127.0.0.1:6520 is still the fastboot endpoint when the device is in bootloader/fastbootd.)
ROOT=$(cd "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/.." && pwd)   # the repository
ADB=$ROOT/cf/arm64/bin/adb
if ! pgrep -f "vsock_tcp_proxy.py --listen 6620" > /dev/null; then
  nohup $ROOT/scripts/vsock_tcp_proxy.py --listen 6620 --port 5555 >> $ROOT/logs/vsock_tcp_proxy.log 2>&1 &
  sleep 1
fi
$ADB disconnect 127.0.0.1:6620 > /dev/null 2>&1
$ADB connect 127.0.0.1:6620
$ADB devices
