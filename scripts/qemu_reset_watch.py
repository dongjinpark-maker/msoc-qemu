#!/usr/bin/env python3
"""Watches one QEMU over an extra QMP socket; used by scripts/qemu-wrap/qemu-system-aarch64.

Why this exists (WSL2 workaround, observed 2026-12-10):
- The userspace vhost_device_vsock daemon stops passing packets after a guest reboot
  when the reboot is a system reset inside the same QEMU process.
- QEMU's vhost-user-vsock device cannot use a reconnecting chardev (device init fails with
  "Failed to set msg fds" because the connection is not up yet), so the daemon cannot simply
  be restarted under a running QEMU.
So the wrapper runs QEMU with -no-reboot: a guest reboot becomes a SHUTDOWN event with
reason "guest-reset" (QEMU stays paused because Cuttlefish passes -no-shutdown). This script
then creates <dir>/restart and tells QEMU to quit; the wrapper sees the flag and starts a
fresh QEMU + vsock daemon with the same arguments. From Cuttlefish's point of view the
wrapper process (the pid it launched) stays alive across guest reboots.

It also kills QEMU if the wrapper process disappears (e.g. SIGKILL from Cuttlefish).
"""
import argparse, json, os, signal, socket, sys, threading, time

def log(msg):
    print(time.strftime("%F %T"), "[reset-watch]", msg, file=sys.stderr, flush=True)

def alive(pid):
    try:
        os.kill(pid, 0); return True
    except OSError:
        return False

def main():
    p = argparse.ArgumentParser()
    p.add_argument("--dir", required=True)
    p.add_argument("--qemu-pid", type=int, required=True)
    p.add_argument("--wrapper-pid", type=int, required=True)
    a = p.parse_args()

    def guard():
        while alive(a.qemu_pid):
            if not alive(a.wrapper_pid):
                log("wrapper is gone, killing QEMU")
                try: os.kill(a.qemu_pid, signal.SIGKILL)
                except OSError: pass
                return
            time.sleep(1)
    threading.Thread(target=guard, daemon=True).start()

    qmp_path = os.path.join(a.dir, "qmp.sock")
    q = None
    while alive(a.qemu_pid) and q is None:
        try:
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); s.connect(qmp_path); q = s
        except OSError:
            time.sleep(0.3)
    if q is None:
        return
    try:
        f = q.makefile("rw")
        f.readline()
        f.write(json.dumps({"execute": "qmp_capabilities"}) + "\n"); f.flush()
        log("QMP connected")
        for line in f:
            try:
                ev = json.loads(line)
            except ValueError:
                continue
            if ev.get("event") == "SHUTDOWN":
                reason = (ev.get("data") or {}).get("reason")
                log(f"SHUTDOWN reason={reason}")
                if reason == "guest-reset":
                    open(os.path.join(a.dir, "restart"), "w").close()
                    f.write(json.dumps({"execute": "quit"}) + "\n"); f.flush()
    except OSError as e:
        log(f"QMP closed: {e}")
    while alive(a.qemu_pid) and alive(a.wrapper_pid):
        time.sleep(0.5)

if __name__ == "__main__":
    main()
