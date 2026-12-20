#!/usr/bin/env python3
"""Time the msoc firmware from reset to the bootloader, standalone (no disks, no Cuttlefish).

Usage: scripts/fw_time.py [--msoc DIR] [--runs N] [--smp N] [--until TEXT] [--qemu FILE]
                          [--lines] [-- extra QEMU arguments]

QEMU runs with the firmware only and its UART on a pipe. Every console line gets the host
time at which its last byte arrived. Times are counted from the start of the QEMU process;
"first output" is the first byte the boot ROM prints, so what comes before it is QEMU's own
start. The table gives, per marker, the median over the runs and the step from the marker
before it. A run ends at --until (default: LK's "welcome to lk").

  --lines   print every console line of the first run with its time (to find new markers)
"""
import argparse, os, re, select, statistics, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the repository
MARKERS = [
    ("first output",              r"Booting Trusted Firmware"),
    ("iROM: fwbl1 checked",       r"SB: fwbl1: signature OK"),
    ("iROM: epbl checked",        r"SB: epbl: signature OK"),
    ("iROM: Booting BL1",         r"iROM: Booting BL1"),
    ("EPBL starts",               r"EPBL: v"),
    ("EPBL: bl2 checked",         r"SB: bl2: signature OK"),
    ("BL2 runs",                  r"BL2: system initialisation"),
    ("EPBL: BL2 returned",        r"EPBL: BL2 returned"),
    ("EPBL: esca_phy0 runs",      r"EPBL: esca_phy0: firmware"),
    ("EPBL: esca_app runs",       r"EPBL: esca_app: firmware"),
    ("EPBL: el3_mon checked",     r"SB: el3_mon: signature OK"),
    ("EPBL: spmc checked",        r"SB: spmc: signature OK"),
    ("EPBL: tos_fw_config checked", r"SB: tos_fw_config: signature OK"),
    ("EPBL: tb_fw_config checked", r"SB: tb_fw_config: signature OK"),
    ("EPBL: tzsw checked",        r"SB: tzsw: signature OK"),
    ("EPBL: bootloader checked",  r"SB: bootloader: signature OK"),
    ("EPBL: Booting EL3_Monitor", r"EPBL: Booting EL3_Monitor"),
    ("EL3_Monitor starts",        r"EL3_Monitor: v"),
    ("Hafnium starts",            r"Initializing Hafnium"),
    ("Trusty starts",             r"initializing trusty"),
    ("LK starts",                 r"welcome to lk"),
]


def one_run(args, extra, want_lines):
    cmd = [args.qemu, "-machine", "msoc,gic-version=%s" % args.gic, "-cpu", args.cpu, "-m", "4096",
           "-smp", str(args.smp), "-accel", "tcg", "-nodefaults", "-display", "none", "-net", "none",
           "-serial", "stdio", "-monitor", "none", "-bios", args.msoc + "/rom.bin",
           "-drive", "if=pflash,unit=1,format=raw,readonly=on,file=" + args.msoc + "/boot0.img",
           "-no-reboot"] + extra
    t0 = time.monotonic()
    p = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    fd = p.stdout.fileno()
    buf, lines, first = b"", [], None
    done = False
    try:
        while not done and time.monotonic() - t0 < args.secs:
            r, _, _ = select.select([fd], [], [], 0.2)
            if not r:
                continue
            data = os.read(fd, 65536)
            if not data:
                break
            now = time.monotonic() - t0
            if first is None:
                first = now
            buf += data
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace").rstrip("\r")
                lines.append((now, text))
                if args.until in text:
                    done = True
    finally:
        if args.threads:
            # CPU time of QEMU's threads at the end of the run (user + system, seconds)
            tick = os.sysconf("SC_CLK_TCK")
            rows = []
            for tid in os.listdir("/proc/%d/task" % p.pid):
                try:
                    st = open("/proc/%d/task/%s/stat" % (p.pid, tid)).read()
                    name = st[st.index("(") + 1:st.rindex(")")]
                    f = st[st.rindex(")") + 2:].split()
                    rows.append((name, int(f[11]) / tick, int(f[12]) / tick))
                except (OSError, ValueError):
                    pass
            print("threads after %.2f s: " % (time.monotonic() - t0) +
                  ", ".join("%s %.2f+%.2f" % r for r in sorted(rows, key=lambda r: -(r[1] + r[2]))[:8]))
        p.terminate()
        try:
            p.wait(timeout=3)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait()
    times = {}
    for label, pattern in MARKERS:
        for t, text in lines:
            if re.search(pattern, text):
                times[label] = t
                break
    if first is not None:
        times["first output"] = first
    if want_lines:
        for t, text in lines:
            print("%8.3f  %s" % (t, text))
        print()
    return times, done


def main():
    argv = sys.argv[1:]
    extra = []
    if "--" in argv:
        i = argv.index("--")
        argv, extra = argv[:i], argv[i + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--msoc", default=ROOT + "/build/msoc")
    ap.add_argument("--qemu", default=ROOT + "/build/qemu/qemu-system-aarch64")
    ap.add_argument("--runs", type=int, default=5)
    ap.add_argument("--smp", type=int, default=0, help="default: MSOC_CPUS of machine.conf, or 4")
    ap.add_argument("--secs", type=float, default=40.0)
    ap.add_argument("--until", default="welcome to lk")
    ap.add_argument("--lines", action="store_true")
    ap.add_argument("--threads", action="store_true", help="print the CPU time of QEMU's threads after each run")
    args = ap.parse_args(argv)
    args.gic, args.cpu = "3", "max"
    conf = args.msoc + "/machine.conf"
    if os.path.exists(conf):
        for line in open(conf):
            if line.startswith("MSOC_GIC_VERSION="):
                args.gic = line.split("=", 1)[1].strip()
            if line.startswith("MSOC_CPU_OPTS=") and line.split("=", 1)[1].strip():
                args.cpu = "max," + line.split("=", 1)[1].strip()
            if line.startswith("MSOC_CPUS=") and not args.smp:
                args.smp = int(line.split("=", 1)[1])
    args.smp = args.smp or 4

    runs = []
    for n in range(args.runs):
        times, done = one_run(args, extra, args.lines and n == 0)
        if not done:
            print("run %d: '%s' not seen in %.0f s" % (n + 1, args.until, args.secs), file=sys.stderr)
        runs.append(times)
    print("firmware: %s, %d runs, -smp %d, -cpu %s%s" % (args.msoc, args.runs, args.smp, args.cpu,
                                                      (", extra: " + " ".join(extra)) if extra else ""))
    print("%-30s %9s %9s %9s %9s" % ("marker", "median s", "step s", "min s", "max s"))
    prev = None
    for label, _ in MARKERS:
        vals = [r[label] for r in runs if label in r]
        if not vals:
            continue
        med = statistics.median(vals)
        step = "" if prev is None else "%9.3f" % (med - prev)
        print("%-30s %9.3f %9s %9.3f %9.3f" % (label, med, step, min(vals), max(vals)))
        prev = med
    a = [r["LK starts"] - r["first output"] for r in runs if "LK starts" in r and "first output" in r]
    if a:
        print("first output -> LK starts: median %.3f s (min %.3f, max %.3f)" % (statistics.median(a), min(a), max(a)))


if __name__ == "__main__":
    main()
