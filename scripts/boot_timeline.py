#!/usr/bin/env python3
"""Time one reboot of the running Cuttlefish device, phase by phase.

Usage: scripts/boot_timeline.py [--out FILE] [--timeout SECONDS] [--no-reboot]

The device has to be up (scripts/s1_launch.sh, adb on 127.0.0.1:6620). The script notes the
end of the console log, runs "adb reboot" and follows the log: every new line gets the host
time at which it appeared, counted from the reboot command. While Android boots nothing is
asked of the device: a shell command per second over adb slows an emulated boot down
noticeably. Boot completion is the line init logs when sys.boot_completed becomes 1. Only
then the launcher is looked for over adb (with the same key events as scripts/s1_smoke.sh).
At the end the boot_progress events of logcat (guest uptime) are added, placed on the host
time axis through the kernel's first line.

Host time depends on what else the host is doing. So the report also gives the CPU time the
new QEMU process has used when Android reports boot completion, split into the vCPU threads
and the rest, and how many CPUs everything else on the host kept busy during the boot
(average and the busiest ten seconds). A boot during which other work used more than about
two CPUs is not a measurement of the device: on this host its time has been seen to double.

  --no-reboot   do not reboot: read the phases of the last boot from the console log and
                logcat only (guest clock, no host times)
"""
import argparse, glob, os, re, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the repository
ADB = [ROOT + "/cf/arm64/bin/adb", "-s", "127.0.0.1:6620"]

# console markers, in boot order: label, regular expression
MARKERS = [
    ("kernel: reboot requested",      r"reboot: Restarting system"),
    ("firmware: first output",        r"Booting Trusted Firmware"),
    ("firmware: iROM -> BL1",         r"iROM: Booting BL1"),
    ("firmware: EPBL -> EL3_Monitor", r"EPBL: Booting EL3_Monitor"),
    ("LK starts",                     r"welcome to lk"),
    ("LK -> kernel",                  r"Starting kernel at"),
    ("kernel: first line",            r"Booting Linux on physical CPU"),
    ("kernel: pKVM initialised",      r"Protected hVHE mode initialized"),
    ("kernel: runs /init",            r"Run /init as init process"),
    ("init: first stage",             r"init: init first stage started"),
    ("init: second stage",            r"init: init second stage started"),
    ("init: starts zygote",           r"init: starting service 'zygote'"),
    ("init: starts bootanim",         r"init: starting service 'bootanim'"),
    ("init: sys.boot_completed = 1",  r"init: processing action \(sys\.boot_completed=1\)"),
]


def adb(args, timeout=10):
    try:
        r = subprocess.run(ADB + args, capture_output=True, text=True, timeout=timeout)
        return r.stdout.replace("\r", "")
    except subprocess.TimeoutExpired:
        return ""


def reconnect():
    subprocess.run([ROOT + "/cf/arm64/bin/adb", "disconnect", "127.0.0.1:6620"], capture_output=True)
    try:
        subprocess.run([ROOT + "/cf/arm64/bin/adb", "connect", "127.0.0.1:6620"], capture_output=True, timeout=10)
    except subprocess.TimeoutExpired:
        pass


def qemu_cpu_time():
    """CPU seconds of the device's QEMU process so far: (vCPU threads user, system, other threads)"""
    tick = os.sysconf("SC_CLK_TCK")
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            cmd = open("/proc/%s/cmdline" % pid, "rb").read().split(b"\0")
            if not cmd[0].endswith(b"qemu-system-aarch64") or b"guest=cvd-1,debug-threads=on" not in cmd:
                continue
            vu = vs = other = 0.0
            for tid in os.listdir("/proc/%s/task" % pid):
                st = open("/proc/%s/task/%s/stat" % (pid, tid)).read()
                name = st[st.index("(") + 1:st.rindex(")")]
                f = st[st.rindex(")") + 2:].split()
                if name.startswith("CPU "):
                    vu += int(f[11]) / tick
                    vs += int(f[12]) / tick
                else:
                    other += (int(f[11]) + int(f[12])) / tick
            return vu, vs, other
        except (OSError, ValueError, IndexError):
            continue
    return None


def host_busy():
    """CPU seconds the whole host has spent not idle so far"""
    f = open("/proc/stat").readline().split()
    v = [int(x) for x in f[1:9]]
    return (sum(v) - v[3] - v[4]) / os.sysconf("SC_CLK_TCK")


def console_log():
    logs = glob.glob("/var/tmp/cvd/%d/*/home/cuttlefish" % os.getuid() + "/instances/cvd-1/logs/kernel.log")
    if not logs:
        sys.exit("no console log: is a device running?")
    return max(logs, key=os.path.getmtime)


def guest_time(line):
    m = re.match(r"\[\s*(\d+\.\d+)\]", line)
    return float(m.group(1)) if m else None


def boot_progress():
    """boot_progress_* and related events of logcat: name -> guest uptime in seconds"""
    out = adb(["shell", "logcat", "-b", "events", "-d", "-v", "raw"], timeout=60)
    ev = {}
    for name, val in re.findall(r"(boot_progress_\w+|sf_stop_bootanim|wm_boot_animation_done):?\s+\[?(\d+)", out):
        ev.setdefault(name, int(val) / 1000.0)
    return ev


def host_speed():
    """seconds for a fixed single-thread loop (best of three): the same work takes longer when
    the host runs slower, e.g. a laptop that has become hot"""
    best = None
    for _ in range(3):
        t = time.perf_counter()
        x = 0
        for i in range(3000000):
            x = (x * 31 + i) & 0xffffffff
        t = time.perf_counter() - t
        best = t if best is None or t < best else best
    return best


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out")
    ap.add_argument("--timeout", type=int, default=900)
    ap.add_argument("--wait-quiet", type=int, default=0, metavar="S",
                    help="before the reboot, wait up to S seconds until other work on the host has used "
                         "less than 1.5 CPUs for 30 seconds")
    ap.add_argument("--no-reboot", action="store_true")
    args = ap.parse_args()
    out = open(args.out, "w") if args.out else None

    def say(text=""):
        print(text)
        if out:
            out.write(text + "\n")
            out.flush()

    subprocess.run([ROOT + "/scripts/s1_adb_connect.sh"], capture_output=True)
    log = console_log()
    lines = []          # (host time or None, text)
    t_boot = t_launcher = None
    cpu_boot = None
    load0 = open("/proc/loadavg").read().split()[:3]
    if args.no_reboot:
        data = open(log, errors="replace").read()
        start = data.rfind("Booting Trusted Firmware")
        lines = [(None, l.rstrip("\r")) for l in data[max(start, 0):].split("\n")]
    else:
        if adb(["shell", "getprop", "sys.boot_completed"]).strip() != "1":
            sys.exit("the device is not up (sys.boot_completed is not 1)")
        if args.wait_quiet:
            waited, quiet = 0, 0
            b0, q0 = host_busy(), sum(qemu_cpu_time() or (0, 0, 0))
            while waited < args.wait_quiet and quiet < 30:
                time.sleep(10)
                waited += 10
                b1, q1 = host_busy(), sum(qemu_cpu_time() or (0, 0, 0))
                quiet = quiet + 10 if ((b1 - b0) - (q1 - q0)) / 10.0 < 1.5 else 0
                b0, q0 = b1, q1
            say("waited %d s for a quiet host%s" % (waited, "" if quiet >= 30 else ": it did not become quiet"))
        speed0 = host_speed()
        pos = os.path.getsize(log)
        t0 = time.monotonic()
        say("%s  adb reboot (console log %s, offset %d)" % (time.strftime("%F %T"), log, pos))
        adb(["reboot"], timeout=20)
        f = open(log, "rb")
        f.seek(pos)
        buf = b""
        next_poll = 0.0
        boot_seen = False
        others = []         # CPUs kept busy by everything but the device's QEMU, per 10 s
        next_load = 10.0
        last_busy, last_qemu, last_t = host_busy(), 0.0, 0.0
        while time.monotonic() - t0 < args.timeout:
            data = f.read()
            now = time.monotonic() - t0
            if now >= next_load and not boot_seen:
                q = qemu_cpu_time()
                busy, qcpu = host_busy(), sum(q) if q else 0.0
                if qcpu >= last_qemu:
                    others.append(max(0.0, (busy - last_busy) - (qcpu - last_qemu)) / (now - last_t))
                last_busy, last_qemu, last_t = busy, qcpu, now
                next_load = now + 10.0
            if data:
                buf += data
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    text = line.decode("utf-8", "replace").rstrip("\r")
                    lines.append((now, text))
                    if not boot_seen and "init: processing action (sys.boot_completed=1)" in text:
                        boot_seen = True
                        t_boot = now
                        cpu_boot = qemu_cpu_time()
                        reconnect()
            else:
                time.sleep(0.01)
            if boot_seen and time.monotonic() >= next_poll:
                next_poll = time.monotonic() + 2.0
                focus = adb(["shell", "dumpsys window | grep mCurrentFocus | head -1"], timeout=15)
                if "launcher3" in focus:
                    t_launcher = time.monotonic() - t0
                    break
                if "mCurrentFocus" not in focus:
                    reconnect()
                adb(["shell", "input keyevent 82; wm dismiss-keyguard; input keyevent 3"], timeout=20)
        f.close()

    # console markers
    rows = []           # label, host time, guest time
    kernel_host0 = None
    for label, pattern in MARKERS:
        for t, text in lines:
            if re.search(pattern, text):
                rows.append((label, t, guest_time(text)))
                if label == "kernel: first line":
                    kernel_host0 = t
                break
    ev = boot_progress()
    order = ["boot_progress_start", "boot_progress_preload_start", "boot_progress_preload_end",
             "boot_progress_system_run", "boot_progress_pms_start", "boot_progress_pms_ready",
             "boot_progress_ams_ready", "boot_progress_enable_screen", "sf_stop_bootanim", "wm_boot_animation_done"]
    for name in order:
        if name in ev:
            host = None if kernel_host0 is None else kernel_host0 + ev[name]
            rows.append(("android: " + name, host, ev[name]))
    if t_launcher is not None:
        rows.append(("adb: launcher in focus", t_launcher, None))
    rows.sort(key=lambda r: (r[1] if r[1] is not None else (r[2] or 0) + 1e6))

    say()
    say("%-36s %10s %9s %10s" % ("phase", "host s", "step s", "guest s"))
    prev = None
    for label, host, guest in rows:
        h = "" if host is None else "%10.2f" % host
        step = "" if host is None or prev is None else "%9.2f" % (host - prev)
        g = "" if guest is None else "%10.2f" % guest
        say("%-36s %10s %9s %10s" % (label, h, step, g))
        if host is not None:
            prev = host
    if not args.no_reboot:
        say()
        say("reboot command -> sys.boot_completed: %s" % ("%.1f s" % t_boot if t_boot else "not reached"))
        say("reboot command -> launcher in focus:  %s" % ("%.1f s" % t_launcher if t_launcher else "not reached"))
        if cpu_boot:
            say("QEMU CPU time at sys.boot_completed: vCPU threads %.1f s (user %.1f, system %.1f), other threads %.1f s" %
                (cpu_boot[0] + cpu_boot[1], cpu_boot[0], cpu_boot[1], cpu_boot[2]))
        say("host load average: %s before, %s after" % (" ".join(load0), " ".join(open("/proc/loadavg").read().split()[:3])))
        say("host speed check (a fixed single-thread loop): %.3f s before, %.3f s after" % (speed0, host_speed()))
        power = []
        for name in ("AC1/online", "BAT1/status", "BAT1/capacity"):
            try:
                power.append("%s %s" % (name, open("/sys/class/power_supply/" + name).read().strip()))
            except OSError:
                pass
        if power:
            say("host power: " + ", ".join(power))
        if others:
            say("other work on the host until sys.boot_completed: %.1f CPUs on average, %.1f in the busiest 10 s%s" %
                (sum(others) / len(others), max(others),
                 "" if sum(others) / len(others) < 2.0 else "  <-- not a clean measurement"))
    # the slow spots of init, by the kernel's clock: gaps between console lines after /init starts
    gl = [(guest_time(t), t) for _, t in lines]
    gl = [(g, t) for g, t in gl if g is not None]
    started = False
    gaps = []
    for (g1, t1), (g2, t2) in zip(gl, gl[1:]):
        if "Run /init" in t1:
            started = True
        if started and g2 - g1 >= 1.0:
            gaps.append((g2 - g1, g1, t1, t2))
    if gaps:
        say()
        say("console silent for 1 s or more after /init started (guest clock):")
        for d, g1, t1, t2 in sorted(gaps, reverse=True)[:12]:
            say("  %5.1f s after %9.2f: %s" % (d, g1, re.sub(r"^\[[^\]]*\]\[[^\]]*\]\s*", "", t1)[:110]))
            say("  %21s then: %s" % ("", re.sub(r"^\[[^\]]*\]\[[^\]]*\]\s*", "", t2)[:110]))
    if out:
        out.close()


if __name__ == "__main__":
    main()
