#!/usr/bin/env python3
"""Test of the msoc sub-system model (machine/hw/arm/msoc_subsys.c) on the test machine
"msoc-subsys-test": the always-on sub-systems without the AP. The script plays the AP through
QEMU's qtest socket: it loads a probe firmware (tests/subsys/probe.S) into the SRAM of a
sub-system, releases its core through the PMU and talks to it through the mailbox.

  tests/subsys/subsys_test.py --qemu build/qemu/qemu-system-aarch64 \
      --apm0 <probe built for the APM0 mailbox> --asm <probe built for the ASM mailbox>

scripts/subsys_test.sh builds the two probes and runs this.
"""
import argparse
import os
import socket
import subprocess
import sys
import tempfile
import time

# AP view of the machine (machine/include/hw/arm/msoc.h)
CHIPID = 0x10000000
PMU = 0x14860000
TICK = 0x14900090
SUBSYS = {
    "apm0": dict(sram=0x0203B000, sram_size=0x57000, mbox=0x14D50000,
                 run=[0x3500, 0x3540]),
    "asm": dict(sram=0x02092000, sram_size=0x8000, mbox=0x14CB0000, run=[0x3580]),
}
INTCR0, INTMR0, INTSR0, INTMSR0, INTGR1, INTSR1 = 0x0C, 0x10, 0x14, 0x18, 0x1C, 0x28
ISSR = 0x100


class QTest:
    def __init__(self, qemu, extra):
        self.buf = b""
        self.dir = tempfile.mkdtemp(prefix="subsys_test.")
        path = os.path.join(self.dir, "qtest.sock")
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(path)
        srv.listen(1)
        self.proc = subprocess.Popen(
            [qemu, "-M", "msoc-subsys-test", "-display", "none", "-monitor", "none",
             "-serial", "none", "-qtest", "unix:" + path, "-qtest-log", "/dev/null"] + extra,
            stdin=subprocess.DEVNULL)
        srv.settimeout(20)
        self.sock, _ = srv.accept()
        self.sock.settimeout(20)

    def cmd(self, line):
        self.sock.sendall(line.encode() + b"\n")
        while True:
            while b"\n" not in self.buf:
                data = self.sock.recv(4096)
                if not data:
                    raise RuntimeError("QEMU closed the qtest socket")
                self.buf += data
            reply, self.buf = self.buf.split(b"\n", 1)
            reply = reply.decode()
            if reply.startswith("OK") or reply.startswith("ERR") or reply.startswith("FAIL"):
                break       # anything else is an asynchronous IRQ line
        if not reply.startswith("OK"):
            raise RuntimeError("%s -> %s" % (line, reply))
        return reply[2:].strip()

    def readl(self, addr):
        return int(self.cmd("readl 0x%x" % addr), 16)

    def writel(self, addr, value):
        self.cmd("writel 0x%x 0x%x" % (addr, value))

    def write(self, addr, data):
        for off in range(0, len(data), 1024):
            chunk = data[off:off + 1024]
            self.cmd("write 0x%x 0x%x 0x%s" % (addr + off, len(chunk), chunk.hex()))

    def close(self):
        try:
            self.sock.close()
        finally:
            self.proc.kill()
            self.proc.wait()
            try:
                os.unlink(os.path.join(self.dir, "qtest.sock"))
                os.rmdir(self.dir)
            except OSError:
                pass


results = []


def check(name, ok, detail=""):
    results.append(ok)
    print("%s  %-58s %s" % ("PASS" if ok else "FAIL", name, detail))


def wait_for(fn, seconds=5.0):
    end = time.time() + seconds
    while time.time() < end:
        if fn():
            return True
        time.sleep(0.01)
    return fn()


def test_subsys(q, name, image):
    s = SUBSYS[name]
    mbox = s["mbox"]
    run0 = PMU + s["run"][0]

    # before the release: the AP reads and writes the SRAM, the core does nothing
    q.write(s["sram"], image)
    check("%s: AP writes the firmware into the SRAM" % name,
          q.readl(s["sram"] + 4) == int.from_bytes(image[4:8], "little"))
    last = s["sram"] + s["sram_size"] - 4
    q.writel(last, 0x5A5AA5A5)
    check("%s: last word of the SRAM" % name, q.readl(last) == 0x5A5AA5A5)
    check("%s: core is held in reset" % name,
          q.readl(run0) == 0 and q.readl(run0 + 4) == 0 and q.readl(mbox + ISSR + 4) == 0)

    # release core 0
    tick0 = q.readl(TICK)
    q.writel(run0, 1)
    check("%s: PMU status follows the release" % name,
          wait_for(lambda: q.readl(run0 + 4) == 1))
    started = wait_for(lambda: q.readl(mbox + INTSR0) & 0x10000)
    check("%s: core starts from the vector table in its SRAM" % name, started)
    check("%s: core reads the chip ID through its window" % name,
          q.readl(mbox + ISSR) == q.readl(CHIPID) != 0, "0x%08x" % q.readl(mbox + ISSR))
    check("%s: marker in ISSR1" % name, q.readl(mbox + ISSR + 4) == 0x4D534F43)
    tick = q.readl(mbox + ISSR + 8)
    check("%s: core reads the tick counter" % name, tick0 <= tick <= q.readl(TICK),
          "%d" % tick)
    check("%s: interrupt 16 pending for the AP" % name,
          q.readl(mbox + INTMSR0) == 0x10000)
    q.writel(mbox + INTMR0, 0x10000)
    check("%s: mask hides it from INTMSR0" % name,
          q.readl(mbox + INTMSR0) == 0 and q.readl(mbox + INTSR0) == 0x10000)
    q.writel(mbox + INTMR0, 0)
    q.writel(mbox + INTCR0, 0x10000)
    check("%s: AP clears it" % name, q.readl(mbox + INTSR0) == 0)

    # AP -> sub-system: the core takes the mailbox interrupt and answers
    for value in (0x12345678, 0xCAFEF00D):
        q.writel(mbox + ISSR + 12, value)
        q.writel(mbox + INTGR1, 1)
        answered = wait_for(lambda: q.readl(mbox + INTSR0) & 0x20000)
        check("%s: core answers a mailbox interrupt" % name,
              answered and q.readl(mbox + ISSR + 16) == (~value & 0xFFFFFFFF)
              and q.readl(mbox + INTSR1) == 0, "0x%08x" % q.readl(mbox + ISSR + 16))
        q.writel(mbox + INTCR0, 0x20000)

    # the core touches the SFR range through its window: a block answers, an empty address is
    # a bus error (CFSR: PRECISERR and BFARVALID)
    for what, addr, cfsr in (("load from a block", 0xA0000000, 0),
                             ("load where no block is", 0xA5000000, 0x8200),
                             ("store where no block is", 0xA5000001, 0x8200)):
        q.writel(mbox + ISSR + 28, 0)
        q.writel(mbox + ISSR + 32, 0)
        q.writel(mbox + ISSR + 24, addr)
        q.writel(mbox + INTGR1, 1)
        answered = wait_for(lambda: q.readl(mbox + INTSR0) & 0x20000)
        got = q.readl(mbox + ISSR + 28)
        check("%s: SFR range, %s: %s" % (name, what, "BusFault" if cfsr else "no fault"),
              answered and q.readl(mbox + ISSR + 24) == 1 and got == cfsr
              and (not cfsr or q.readl(mbox + ISSR + 32) == addr & ~1), "CFSR 0x%x" % got)
        q.writel(mbox + INTCR0, 0x20000)
    q.writel(mbox + ISSR + 24, 0)

    # the set and clear aliases of the PMU: clear bit 0 -> back into reset
    q.writel(run0 | 0x8000, 0)
    stopped = wait_for(lambda: q.readl(run0 + 4) == 0)
    check("%s: clear alias of the PMU puts the core into reset" % name,
          q.readl(run0) == 0 and stopped)
    q.writel(mbox + ISSR + 12, 0x11111111)
    q.writel(mbox + INTGR1, 1)
    time.sleep(0.2)
    check("%s: a core in reset does not answer" % name,
          q.readl(mbox + INTSR0) == 0 and q.readl(mbox + INTSR1) == 1)
    q.writel(mbox + 0x20, 1)       # INTCR1: take the request back

    # release again through the set alias: the firmware starts again from the SRAM
    q.writel(run0 | 0xC000, 0)
    again = wait_for(lambda: q.readl(mbox + INTSR0) & 0x10000)
    check("%s: set alias releases the core, firmware starts again" % name,
          again and q.readl(mbox + ISSR + 20) == 2, "starts: %d" % q.readl(mbox + ISSR + 20))
    q.writel(mbox + INTCR0, 0x10000)

    if len(s["run"]) > 1:
        run1 = PMU + s["run"][1]
        q.writel(run1, 1)
        second = wait_for(lambda: q.readl(mbox + ISSR + 20) == 3)
        check("%s: second core starts on its own run line" % name,
              second and q.readl(run1 + 4) == 1, "starts: %d" % q.readl(mbox + ISSR + 20))
        q.writel(run1, 0)
        wait_for(lambda: q.readl(run1 + 4) == 0)
    q.writel(run0, 0)
    check("%s: all cores back in reset" % name, wait_for(lambda: q.readl(run0 + 4) == 0))
    check("%s: SRAM content is kept while the cores are in reset" % name,
          q.readl(last) == 0x5A5AA5A5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--apm0", required=True)
    ap.add_argument("--asm", required=True)
    args, extra = ap.parse_known_args()
    images = {"apm0": open(args.apm0, "rb").read(), "asm": open(args.asm, "rb").read()}
    q = QTest(args.qemu, extra)
    try:
        check("chip ID", q.readl(CHIPID) == 0xE9965000, "0x%08x" % q.readl(CHIPID))
        t = q.readl(TICK)
        time.sleep(0.1)
        dt = q.readl(TICK) - t
        check("tick counter runs at 32.768 kHz", 2500 < dt < 9000, "%d ticks in 0.1 s" % dt)
        for name in ("apm0", "asm"):
            test_subsys(q, name, images[name])
        # the two sub-systems are separate: ASM's start did not touch APM0's mailbox
        check("mailboxes are separate", q.readl(SUBSYS["apm0"]["mbox"] + ISSR + 20) == 3
              and q.readl(SUBSYS["asm"]["mbox"] + ISSR + 20) == 2)
    finally:
        q.close()
    # msoc itself: the monitor lists the sub-system cores too
    p = subprocess.run([args.qemu, "-M", "msoc", "-cpu", "max", "-smp", "8", "-S", "-display",
                        "none", "-nodefaults", "-monitor", "stdio"], input="info cpus\nquit\n",
                       capture_output=True, text=True, timeout=30)
    n = p.stdout.count("CPU #")
    check("msoc: monitor lists the cores of AP and sub-systems", p.returncode == 0 and n == 11,
          "%d cores, exit status %d" % (n, p.returncode))
    print("%d passed, %d failed" % (results.count(True), results.count(False)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
