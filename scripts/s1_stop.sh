#!/bin/bash
# Stop and remove the Cuttlefish device (disks and logs under /var/tmp/cvd are deleted)
# and stop the adb proxy. Use `cvd stop` instead to keep the device state; `cvd start` then needs
# the flags the device was created with (plan.md, section 4, 2026-12-14): without them it
# reassembles the device with defaults and removes the RPMB data.
pkill -f "vsock_tcp_proxy.py --listen 6620"
sg kvm -c "sg cvdnetwork -c \"sg render -c 'cvd remove'\""
