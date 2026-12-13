#!/usr/bin/env python3
"""Ask the running device's QEMU a monitor question, e.g. "info jit" (TLB flush and
translation counters).

Usage: scripts/qprof/qemu_info.py ["info jit"] [--sock PATH]

Uses the QMP socket that Cuttlefish gives QEMU (qemu_monitor.sock in the instance's
internal directory) and the human-monitor-command of QMP. Read-only questions only.
"""
import argparse, glob, json, socket, sys


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", nargs="?", default="info jit")
    ap.add_argument("--sock", default=None)
    args = ap.parse_args()
    if not args.command.startswith("info "):
        sys.exit("only \"info ...\" commands")
    path = args.sock or (glob.glob("/tmp/cf_avd_*/cvd-1/internal/qemu_monitor.sock") or [None])[0]
    if path is None:
        sys.exit("no qemu_monitor.sock: is a device running?")
    s = socket.socket(socket.AF_UNIX)
    s.settimeout(10)
    s.connect(path)
    f = s.makefile("rw")

    def reply():
        while True:
            m = json.loads(f.readline())
            if "return" in m or "error" in m:
                return m

    json.loads(f.readline())            # greeting
    f.write(json.dumps({"execute": "qmp_capabilities"}) + "\n")
    f.flush()
    reply()
    f.write(json.dumps({"execute": "human-monitor-command", "arguments": {"command-line": args.command}}) + "\n")
    f.flush()
    m = reply()
    print(m.get("return", m))


if __name__ == "__main__":
    main()
