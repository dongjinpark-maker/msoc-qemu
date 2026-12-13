#!/usr/bin/env python3
"""Gate for the Cuttlefish sensor data channel (host sensors_simulator -> guest sensors HAL).

Why: once the guest HAL has connected, sensors_simulator writes the current sensor values
to the data channel every two seconds and never stops. The channel is a virtio console port
(a tty in the guest). After a guest reboot the data is already waiting when the new HAL
opens the port, so the first bytes the HAL reads are not at a message boundary (data taken
before the tty is in raw mode, or left over from the previous boot). The HAL then waits for
a message of a bogus length while holding its lock, and Android never reaches
boot_completed. plan.md, section 4, 2026-12-11.

What: the QEMU wrapper puts this process between the simulator and QEMU.

  simulator --> <cuttlefish>/sensors_data_fifo_vm.in --> [gate] --> <dir>/sensors_data.in --> QEMU
  QEMU --> <dir>/sensors_control.out --> [gate] --> <cuttlefish>/sensors_control_fifo_vm.out

  (the other two directions are symlinks to the Cuttlefish FIFOs, made by the wrapper)

For each run of QEMU the gate drops the simulator's data until the guest HAL has shown up on
the control channel and --holdoff seconds have passed; from then on it forwards whole
messages only. A message is an 8-byte header (command and response bit, payload length,
both little-endian 32 bit) and the payload. When QEMU exits, the gate starts over.

The gate outlives QEMU restarts; the wrapper sends SIGUSR1 before it starts QEMU again and
stops the gate at the end.
"""
import argparse
import errno
import os
import select
import signal
import stat
import struct
import sys
import time

MAX_PAYLOAD = 65536     # a longer payload means the framing assumption is wrong


def log(msg):
    sys.stderr.write("%s [sensors-gate] %s\n" % (time.strftime("%F %T"), msg))
    sys.stderr.flush()


def make_fifo(path):
    try:
        if not stat.S_ISFIFO(os.stat(path).st_mode):
            os.unlink(path)
            os.mkfifo(path, 0o600)
    except FileNotFoundError:
        os.mkfifo(path, 0o600)


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--host-data", required=True, help="FIFO the simulator writes data to")
    p.add_argument("--guest-data", required=True, help="FIFO QEMU reads data from (created)")
    p.add_argument("--guest-ctl", required=True, help="FIFO QEMU writes control to (created)")
    p.add_argument("--host-ctl", required=True, help="FIFO the simulator reads control from")
    p.add_argument("--holdoff", type=float, default=5.0,
                   help="seconds between the guest's first control message and forwarding")
    a = p.parse_args()

    signal.signal(signal.SIGPIPE, signal.SIG_IGN)
    restart = []            # SIGUSR1 from the wrapper: a new QEMU is about to start
    signal.signal(signal.SIGUSR1, lambda *_: restart.append(1))
    make_fifo(a.guest_data)
    make_fifo(a.guest_ctl)

    host_data = os.open(a.host_data, os.O_RDONLY | os.O_NONBLOCK)
    host_ctl = os.open(a.host_ctl, os.O_RDWR)        # read-write: never blocks in open
    guest_ctl = os.open(a.guest_ctl, os.O_RDONLY | os.O_NONBLOCK)
    guest_data = -1         # opened when there is something to forward and QEMU is there

    buf = b""               # simulator data not yet cut into messages
    raw = False             # framing lost: pass bytes through
    forward_at = None       # time to start forwarding; None: guest HAL not seen in this run
    forwarding = False
    dropped = forwarded = 0
    log("started, holdoff %.1f s" % a.holdoff)

    def new_run(why):
        nonlocal guest_ctl, guest_data, forward_at, forwarding, dropped, forwarded
        log("%s: gate closed (last run: dropped %d, forwarded %d messages)" %
            (why, dropped, forwarded))
        if guest_data >= 0:
            os.close(guest_data)
            guest_data = -1
        # reopening the FIFOs gives the next QEMU empty pipes
        os.close(guest_ctl)
        guest_ctl = os.open(a.guest_ctl, os.O_RDONLY | os.O_NONBLOCK)
        forward_at = None
        forwarding = False
        dropped = forwarded = 0

    def to_guest(data):
        """Write one message to QEMU. True if it was taken."""
        nonlocal guest_data
        try:
            if guest_data < 0:
                guest_data = os.open(a.guest_data, os.O_WRONLY | os.O_NONBLOCK)
            # at most PIPE_BUF bytes: written whole or not at all
            return os.write(guest_data, data) == len(data)
        except OSError as e:
            if e.errno in (errno.EAGAIN, errno.ENXIO):
                return False            # pipe full (guest not reading) or QEMU not there
            if e.errno == errno.EPIPE:
                new_run("QEMU closed the data pipe")
                return False
            raise

    poller = select.poll()
    while True:
        poller.register(host_data, select.POLLIN)
        poller.register(guest_ctl, select.POLLIN)
        events = dict(poller.poll(200))
        poller.unregister(host_data)
        poller.unregister(guest_ctl)

        if restart:
            restart.clear()
            new_run("new QEMU run")
            continue

        if forward_at is not None and not forwarding and time.time() >= forward_at:
            forwarding = True
            log("gate open: forwarding sensor data (dropped %d messages before)" % dropped)

        ev = events.get(guest_ctl, 0)
        if ev & select.POLLIN:
            try:
                data = os.read(guest_ctl, 65536)
            except BlockingIOError:
                data = b""
            if data:
                os.write(host_ctl, data)
                if forward_at is None:
                    forward_at = time.time() + a.holdoff
                    log("guest HAL on the control channel; gate opens in %.1f s" % a.holdoff)
        if ev & select.POLLHUP and not ev & select.POLLIN:
            new_run("QEMU exited")
            continue

        if events.get(host_data, 0) & select.POLLIN:
            try:
                buf += os.read(host_data, 65536)
            except BlockingIOError:
                pass
            while True:
                if raw:
                    if buf and forwarding:
                        to_guest(buf[:4096])
                    buf = b""
                    break
                if len(buf) < 8:
                    break
                size = struct.unpack_from("<I", buf, 4)[0]
                if size > MAX_PAYLOAD:
                    log("payload length %d: not the expected framing, passing bytes through"
                        % size)
                    raw = True
                    continue
                if len(buf) < 8 + size:
                    break
                msg, buf = buf[:8 + size], buf[8 + size:]
                if forwarding and to_guest(msg):
                    forwarded += 1
                else:
                    dropped += 1


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
