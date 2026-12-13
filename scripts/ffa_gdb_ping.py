#!/usr/bin/env python3
"""Make FF-A calls from the normal world of a running guest, through QEMU's gdb stub.

For the Hafnium configurations of the msoc machine (MSOC_SECURE_OS=hafnium) when there is
no Android userspace to load a kernel module from: a standalone run of the boot chain is
enough. The calls take the path a kernel module's calls take:
EL1 -> pKVM (EL2) -> SPMD (EL3) -> Hafnium (S-EL2) -> partition (S-EL1).

Usage:
  QEMU_EXTRA="-gdb tcp:127.0.0.1:12451" BOOT_CHAIN=msoc MSOC_DIR=<dir> \\
      scripts/lk_run_standalone.sh 600 > console.log &
  (wait for "init: init second stage started" on the console)
  scripts/ffa_gdb_ping.py 12451 [trusty|testsp]

  trusty (default)  Trusty as the partition (MSOC_SP=trusty): version negotiation, the
                    messages of Trusty's lib/sm, FFA_RUN, every CPU's execution context
  testsp            the project's test partition (secure/testsp): echo, notifications

How it works. One CPU that is stopped in the kernel's idle loop is borrowed: x0..x17 are
loaded with the call, the PC is pointed at an "smc #0" instruction of the kernel text and
the machine runs until the instruction after it; then the results are read. When the
script is done the CPU gets its registers back and the machine runs on. The borrowed
context runs with interrupts enabled: pKVM returns to the kernel and repeats an FF-A call
while a partition asks for a retry, and the kernel has to take its pending interrupts
meanwhile. That is why only an idle CPU is used: it holds no locks.
The Trusty console lines that the calls cause appear on the QEMU console, not here.
"""
import socket
import struct
import sys
import time

FFA_ERROR = 0x84000060
FFA_SUCCESS = 0x84000061
FFA_SUCCESS64 = 0xC4000061
FFA_INTERRUPT = 0x84000062
FFA_VERSION = 0x84000063
FFA_ID_GET = 0x84000069
FFA_MSG_WAIT = 0x8400006B
FFA_RUN = 0x8400006D
FFA_DIRECT_REQ32 = 0x8400006F
FFA_DIRECT_RESP32 = 0x84000070
FFA_DIRECT_REQ64 = 0xC400006F
FFA_DIRECT_RESP64 = 0xC4000070
FFA_NOTIFICATION_BITMAP_CREATE = 0x8400007D
FFA_NOTIFICATION_BIND = 0x8400007F
FFA_NOTIFICATION_SET = 0x84000081
FFA_NOTIFICATION_GET = 0x84000082
FFA_NOTIFICATION_INFO_GET64 = 0xC4000083

NAMES = {FFA_ERROR: "FFA_ERROR", FFA_SUCCESS: "FFA_SUCCESS", FFA_SUCCESS64: "FFA_SUCCESS64",
         FFA_INTERRUPT: "FFA_INTERRUPT", FFA_MSG_WAIT: "FFA_MSG_WAIT",
         FFA_DIRECT_RESP32: "FFA_MSG_SEND_DIRECT_RESP32",
         FFA_DIRECT_RESP64: "FFA_MSG_SEND_DIRECT_RESP64"}

# the first (here: only) secure partition
SP_ID = 0x8001

# Trusty, trusty/kernel/lib/sm/include/lib/sm/smcall.h: message in x3 of a direct request
TRUSTY_FFA_MSG_RUN_FASTCALL = 0
TRUSTY_FFA_MSG_RUN_NOPCALL = 3
TRUSTY_FFA_MSG_IS_IDLE = 4
SMC_FC_GET_NEXT_IRQ = 0xBC000003
SMC_FC_GET_VERSION_STR = 0xBC00000A
SMC_FC_GET_SMP_MAX_CPUS = 0xBC00000D

# test partition, secure/testsp/testsp_proto.h
TESTSP_CMD_ECHO = 1
TESTSP_CMD_NOTIF_BIND = 5
TESTSP_CMD_NOTIF_STATE = 6
TESTSP_CMD_NOTIF_SET = 7
TESTSP_NOTIF_TO_PARTITION = 3
TESTSP_NOTIF_FROM_PARTITION = 5

SMC_INSN = 0xd4000003
RET_INSN = 0xd65f03c0
WFI_INSN = 0xd503207f
MASK64 = (1 << 64) - 1


def s64(v):
    v &= MASK64
    return v - (1 << 64) if v >> 63 else v


class Gdb:
    """The few packets of the gdb remote protocol that are needed here."""

    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=600)
        self.buf = b""

    def cmd(self, data):
        data = data.encode()
        self.s.sendall(b"$" + data + b"#" + b"%02x" % (sum(data) & 0xff))
        return self.recv()

    def recv(self):
        while True:
            i = self.buf.find(b"$")
            j = self.buf.find(b"#", i + 1) if i >= 0 else -1
            if i >= 0 and j >= 0 and len(self.buf) >= j + 3:
                pkt = self.buf[i + 1:j]
                self.buf = self.buf[j + 3:]
                self.s.sendall(b"+")
                return pkt.decode(errors="replace")
            d = self.s.recv(65536)
            if not d:
                raise SystemExit("the gdb stub closed the connection")
            self.buf += d

    def interrupt(self):
        self.s.sendall(b"\x03")
        return self.recv()

    def run_for(self, seconds):
        """Let the machine run for a moment and stop it again."""
        self.s.sendall(b"$c#63")
        time.sleep(seconds)
        return self.interrupt()

    def threads(self):
        """One thread per CPU; thread id = CPU number + 1."""
        out = []
        r = self.cmd("qfThreadInfo")
        while r.startswith("m"):
            out += r[1:].split(",")
            r = self.cmd("qsThreadInfo")
        return out

    def select(self, tid):
        if self.cmd("Hg%s" % tid) != "OK":
            raise SystemExit("cannot select cpu thread %s" % tid)

    def regs(self):
        """x0..x30, sp, pc (list of 33) and cpsr of the selected CPU."""
        raw = bytes.fromhex(self.cmd("g")[:(33 * 8 + 4) * 2])
        return list(struct.unpack("<33Q", raw[:264])), struct.unpack("<I", raw[264:268])[0]

    def setreg(self, n, val, size=8):
        if self.cmd("P%x=%s" % (n, val.to_bytes(size, "little").hex())) != "OK":
            raise SystemExit("cannot write register %d" % n)

    def mem(self, addr, ln):
        r = self.cmd("m%x,%x" % (addr, ln))
        return None if r.startswith("E") else bytes.fromhex(r)

    def breakpoint(self, addr, on):
        self.cmd("%s1,%x,4" % ("Z" if on else "z", addr))


def idle(g):
    """Is the selected CPU waiting in the kernel's idle loop (stopped after its wfi)?

    Only such a CPU is borrowed: it holds no locks, so interrupt handlers that run in the
    borrowed context cannot deadlock against it.
    """
    x, cpsr = g.regs()
    if (cpsr & 0xf) != 5 or (x[32] >> 48) != 0xffff:
        return False
    insn = g.mem(x[32] - 4, 4)
    return insn is not None and struct.unpack("<I", insn)[0] == WFI_INSN


def find_smc(g, pc):
    """Address of an "smc #0" in the kernel text around pc."""
    base, chunk = pc & ~0x3ff, 0x400
    for n in range(64 * 1024):
        for addr in (base - n * chunk, base + (n + 1) * chunk):
            m = g.mem(addr, chunk)
            if m is None:
                continue
            words = struct.unpack("<%dI" % (len(m) // 4), m)
            for i, w in enumerate(words):
                if w != SMC_INSN or i == 0 or words[i - 1] == 0:
                    continue
                # code, not data: the function returns within the next instructions
                tail = g.mem(addr + 4 * i + 4, 0x100)
                if tail and RET_INSN in struct.unpack("<%dI" % (len(tail) // 4), tail):
                    return addr + 4 * i
    raise SystemExit("no smc instruction found near the kernel pc")


class Caller:
    """SMCs in the context of one borrowed CPU."""

    def __init__(self, g, tid, smc):
        self.g, self.tid, self.smc = g, tid, smc
        self.cpu = int(tid, 16) - 1

    def __enter__(self):
        self.g.select(self.tid)
        self.saved, self.saved_cpsr = self.g.regs()
        self.g.breakpoint(self.smc + 4, True)
        return self

    def __exit__(self, *exc):
        g = self.g
        g.breakpoint(self.smc + 4, False)
        g.select(self.tid)
        for i in range(33):
            g.setreg(i, self.saved[i])
        g.setreg(33, self.saved_cpsr, 4)

    def call(self, *args, timeout=60):
        """One SMC with x0.. = args and the rest up to x17 zero. Returns x0..x7."""
        g = self.g
        g.select(self.tid)
        a = list(args) + [0] * (18 - len(args))
        for i in range(18):
            g.setreg(i, a[i] & MASK64)
        g.setreg(32, self.smc)
        g.setreg(33, (self.saved_cpsr & 0xf0000000) | 0x5, 4)   # EL1h, interrupts enabled
        deadline = time.time() + timeout
        while True:
            g.s.settimeout(max(1, deadline - time.time()))
            try:
                r = g.cmd("c")
            except OSError:
                print("  no return within %d s, stopped: %s" % (timeout, g.interrupt()[:40]))
                for t in g.threads():
                    g.select(t)
                    x, cpsr = g.regs()
                    print("  cpu %d: pc %016x cpsr %08x x0 %x x1 %x" %
                          (int(t, 16) - 1, x[32], cpsr, x[0], x[1]))
                raise SystemExit("the call did not return")
            i = r.find("thread:")
            tid = r[i + 7:].split(";")[0] if i >= 0 else self.tid
            g.select(tid)
            x, _ = g.regs()
            if int(tid, 16) == int(self.tid, 16) and x[32] == self.smc + 4 and \
                    x[31] == self.saved[31]:
                break
            # the kernel itself came through this function (another CPU, or an interrupt
            # handler on this one): step it over the breakpoint
            g.breakpoint(self.smc + 4, False)
            g.cmd("vCont;s:%s" % tid)
            g.breakpoint(self.smc + 4, True)
        g.s.settimeout(600)
        return x[:8]

    def show(self, what, r):
        print("%-50s -> %s  x1 %#x  x2 %#x  x3 %#x (%d)  x4 %#x" %
              (what, NAMES.get(r[0] & 0xffffffff, "%#x" % r[0]), r[1], r[2], r[3],
               s64(r[3]), r[4]))
        return r

    def direct(self, what, x3, x4=0, x5=0, x6=0, x7=0, wide=True):
        """Direct request to the partition; the data words are x3..x7."""
        return self.show(what, self.call(FFA_DIRECT_REQ64 if wide else FFA_DIRECT_REQ32,
                                         SP_ID, 0, x3, x4, x5, x6, x7))

    def info_get(self):
        """FFA_NOTIFICATION_INFO_GET: who waits for the CPU or has notifications."""
        r = self.show("FFA_NOTIFICATION_INFO_GET", self.call(FFA_NOTIFICATION_INFO_GET64))
        if (r[0] & 0xffffffff) != FFA_SUCCESS64:
            return
        ids = [(r[3 + i // 4] >> (16 * (i % 4))) & 0xffff for i in range(20)]
        pos = 0
        for n in range((r[2] >> 7) & 0x1f):
            count = (r[2] >> (12 + 2 * n)) & 3
            print("    partition %#x, vcpus %s" % (ids[pos], ids[pos + 1:pos + 1 + count]))
            pos += 1 + count

    def run_until_idle(self, limit=40):
        """What a normal-world scheduler does for Trusty: FFA_RUN until it is idle."""
        for n in range(limit):
            r = self.call(FFA_DIRECT_REQ64, SP_ID, 0, TRUSTY_FFA_MSG_IS_IDLE)
            if (r[0] & 0xffffffff) != FFA_DIRECT_RESP64:
                self.show("cpu %d: direct IS_IDLE" % self.cpu, r)
                return
            if s64(r[3]) == 1:
                print("cpu %d: Trusty is idle (IS_IDLE -> 1) after %d FFA_RUN" % (self.cpu, n))
                return
            self.show("cpu %d: IS_IDLE -> 0, FFA_RUN(vcpu %d)" % (self.cpu, self.cpu),
                      self.call(FFA_RUN, (SP_ID << 16) | self.cpu))
        print("cpu %d: Trusty is still not idle after %d FFA_RUN" % (self.cpu, limit))


def version(c):
    r = c.call(FFA_VERSION, 0x10002)
    print("%-50s -> %#x" % ("FFA_VERSION(1.2)", r[0] & 0xffffffff))


def trusty(g, tid, smc):
    with Caller(g, tid, smc) as c:
        version(c)
        # The first call after FFA_VERSION: before pKVM answers, it tells Trusty about the
        # host (framework message "VM created") and runs Trusty for that (FFA_RUN).
        c.show("FFA_ID_GET", c.call(FFA_ID_GET))
        c.info_get()
        c.run_until_idle()

        r = c.direct("direct: RUN_FASTCALL SMC_FC_GET_VERSION_STR(-1)",
                     TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_VERSION_STR, 0xffffffff)
        if (r[0] & 0xffffffff) == FFA_DIRECT_RESP64 and 0 < s64(r[3]) < 512:
            text = ""
            for i in range(s64(r[3])):
                text += chr(c.call(FFA_DIRECT_REQ64, SP_ID, 0, TRUSTY_FFA_MSG_RUN_FASTCALL,
                                   SMC_FC_GET_VERSION_STR, i)[3] & 0xff)
            print("    Trusty's version string, one character per request: %r" % text)
        c.direct("direct: RUN_FASTCALL SMC_FC_GET_SMP_MAX_CPUS",
                 TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_SMP_MAX_CPUS)
        c.direct("direct: RUN_FASTCALL SMC_FC_GET_NEXT_IRQ",
                 TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_NEXT_IRQ)
        c.direct("direct, 32-bit: RUN_FASTCALL SMC_FC_GET_SMP_MAX_CPUS",
                 TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_SMP_MAX_CPUS, wide=False)
        c.direct("direct: IS_IDLE", TRUSTY_FFA_MSG_IS_IDLE)
        c.direct("direct: RUN_NOPCALL(0, 0, 0)", TRUSTY_FFA_MSG_RUN_NOPCALL)
        c.info_get()
        c.run_until_idle()
        c.direct("direct: a message Trusty does not know (99)", 99)
        c.show("FFA_RUN(vcpu %d)" % c.cpu, c.call(FFA_RUN, (SP_ID << 16) | c.cpu))
        c.info_get()

    # Trusty has one execution context per CPU; a request reaches the one of the calling
    # CPU. A CPU that is busy at the moment gets a few more chances.
    todo = g.threads()
    for attempt in range(20):
        for t in list(todo):
            g.select(t)
            if not idle(g):
                continue
            todo.remove(t)
            with Caller(g, t, smc) as c:
                c.run_until_idle()
                c.direct("cpu %d direct: RUN_FASTCALL SMC_FC_GET_SMP_MAX_CPUS" % c.cpu,
                         TRUSTY_FFA_MSG_RUN_FASTCALL, SMC_FC_GET_SMP_MAX_CPUS)
        if not todo:
            break
        g.run_for(0.3)
    for t in todo:
        print("cpu %d was never idle when looked at, skipped" % (int(t, 16) - 1))


def testsp(g, tid, smc):
    to_sp, from_sp = 1 << TESTSP_NOTIF_TO_PARTITION, 1 << TESTSP_NOTIF_FROM_PARTITION
    with Caller(g, tid, smc) as c:
        def sp(what, cmd, arg=0):
            r = c.direct(what, cmd, arg)
            print("    status %d  data1 %#x  data2 %#x  data3 %#x" % (s64(r[3]), r[4], r[5], r[6]))

        version(c)
        c.show("FFA_ID_GET", c.call(FFA_ID_GET))
        sp("direct: TESTSP_CMD_ECHO(41)", TESTSP_CMD_ECHO, 41)
        sp("direct: TESTSP_CMD_ECHO(0x1122334455667788)", TESTSP_CMD_ECHO, 0x1122334455667788)
        # notifications in both directions, as modules/msoc_ffa_test does through arm_ffa
        c.show("FFA_NOTIFICATION_BITMAP_CREATE(vm 0, 4 vcpus)",
               c.call(FFA_NOTIFICATION_BITMAP_CREATE, 0, 4))
        sp("direct: TESTSP_CMD_NOTIF_STATE (clear)", TESTSP_CMD_NOTIF_STATE)
        sp("direct: TESTSP_CMD_NOTIF_BIND", TESTSP_CMD_NOTIF_BIND, to_sp)
        c.show("FFA_NOTIFICATION_SET(to the partition, %#x)" % to_sp,
               c.call(FFA_NOTIFICATION_SET, SP_ID, 0, to_sp, 0))
        c.info_get()
        c.show("FFA_RUN(vcpu 0)", c.call(FFA_RUN, SP_ID << 16))
        sp("direct: TESTSP_CMD_NOTIF_STATE", TESTSP_CMD_NOTIF_STATE)
        c.show("FFA_NOTIFICATION_BIND(from the partition, %#x)" % from_sp,
               c.call(FFA_NOTIFICATION_BIND, SP_ID << 16, 0, from_sp, 0))
        sp("direct: TESTSP_CMD_NOTIF_SET", TESTSP_CMD_NOTIF_SET, from_sp)
        c.info_get()
        r = c.show("FFA_NOTIFICATION_GET(from partitions)",
                   c.call(FFA_NOTIFICATION_GET, c.cpu << 16, 1))
        print("    notifications from partitions: %#x" %
              ((r[2] & 0xffffffff) | ((r[3] & 0xffffffff) << 32)))


def main():
    if len(sys.argv) < 2:
        raise SystemExit(__doc__)
    script = sys.argv[2] if len(sys.argv) > 2 else "trusty"
    if script not in ("trusty", "testsp"):
        raise SystemExit("unknown script: %s" % script)
    g = Gdb(int(sys.argv[1]))
    g.cmd("?")                      # connecting has stopped the machine
    tid = None
    for attempt in range(20):
        for t in g.threads():
            g.select(t)
            x, cpsr = g.regs()
            is_idle = idle(g)
            print("cpu %d: pc %016x cpsr %08x%s" %
                  (int(t, 16) - 1, x[32], cpsr, " (idle)" if is_idle else ""))
            if tid is None and is_idle:
                tid, pc = t, x[32]
        if tid is not None:
            break
        g.run_for(0.3)
    if tid is None:
        g.cmd("D")
        raise SystemExit("no CPU is idle in the kernel; try again")
    smc = find_smc(g, pc)
    print("calls from cpu %d, through the smc at %016x" % (int(tid, 16) - 1, smc))
    try:
        (trusty if script == "trusty" else testsp)(g, tid, smc)
    finally:
        g.cmd("D")                  # detach: the machine runs on


if __name__ == "__main__":
    main()
