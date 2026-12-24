#!/usr/bin/env python3
"""Test of the ESCA firmware (subsys/esca) on the test machine "msoc-subsys-test".

The script plays the AP through QEMU's qtest socket and does what the kernel's ESCA v3 driver
does (esca_drv.c, esca_ipc_v3.c of the Galaxy S26 kernel source), in the same order: it loads
the two images, releases the cores through the PMU, walks struct esca_framework at
initdata-base of each SRAM, takes the mailbox description from there and then sends requests:
write the words, raise the channel's interrupt, wait for IRQ_RESPONDED and the address of the
response, wait for SLAVE_RESPONDED, read the answer, mark it MASTER_RECEIVED. Responses of
queued channels are taken from the channel's queue under the two-party lock.

  tests/subsys/esca_ipc_test.py --qemu build/qemu/qemu-system-aarch64 \
      --phy0 build/esca/esca_phy0.bin --app build/esca/esca_app.bin

scripts/subsys_test.sh esca builds the firmware and runs this.
"""
import argparse
import struct
import sys
import time

from subsys_test import PMU, TICK, QTest, check, results, wait_for

# what the device tree of the Exynos 2600 says about the two layers
LAYERS = {
    "phy0": dict(sram=0x0203B000, sram_size=0x57000, initdata=0xE300, run=0x3500,
                 mbox=0x14D50000, framework_ch=19, absent_ch=20, irqsync_ch=1,
                 noti_ch=4, async_ch=3, num_ch=5, num_plugins=9),
    "app": dict(sram=0x02092000, sram_size=0x8000, initdata=0x7D00, run=0x3580,
                mbox=0x14CB0000, framework_ch=16, absent_ch=17, irqsync_ch=1,
                noti_ch=3, async_ch=4, num_ch=7, num_plugins=8),
}
GREBE_REMAP_OFFSET = 0x90000000
IRQ_RESPONDED, SLAVE_RESPONDED, MASTER_RECEIVED = 0x2AFE2AFE, 0xE2CAE2CA, 0xA9A9A9A9
IPCF_ASYNC, IPCF_IRQ, IPCF_DYNRESP, IPCF_VIRT = 2, 4, 8, 16
TEST, STOP, STOP_WDT, PROF_START, PROF_END = 1 << 23, 1 << 22, 1 << 27, 1 << 24, 1 << 25
ERR_NOPLUGIN, ERR_REJECTED = 10, 11
TEST_NOTIFY = 0x4E4F5449
TEST_BURN = 0x4255524E
RST_STAT, SWRESET = 0x0404, 1 << 29
TIMEOUT = 2.0


def hdist(a, b):
    return bin(a ^ b).count("1")


class Timeout(Exception):
    pass


class Layer:
    """One ESCA layer as the kernel driver sees it."""

    def __init__(self, q, name):
        self.q, self.name = q, name
        self.__dict__.update(LAYERS[name])

    def rd(self, off):
        return self.q.readl(self.sram + off)

    def wr(self, off, value):
        self.q.writel(self.sram + off, value)

    def rdb(self, off):
        return (self.rd(off & ~3) >> (8 * (off & 3))) & 0xFF

    def ptr_ok(self, addr):
        # is_err_esca_fw_ptr() of the driver
        return addr != 0 and self.sec_size <= addr <= self.sec_size + self.nsec_size

    def probe(self):
        """esca_ipc_hw_init(), esca_ipc_ch_init(), esca_ipc_misc_init(), log_buffer_init()"""
        fw = self.initdata
        self.plugins = self.rd(fw + 0)
        dbg = self.rd(self.plugins + 48)                   # plugins[0].dbg: struct framework_dbg
        self.sec_size, self.nsec_size = self.rd(dbg + 4), self.rd(dbg + 8)
        ipc = self.rd(fw + 8)
        domain = self.rd(ipc + 0)                           # domain 0: the AP
        self.domain = domain
        self.n_ch = self.rdb(domain + 0)
        self.channels = self.rd(domain + 4)
        hw = domain + 8
        self.fw_polarity = self.rdb(hw + 0)
        self.pol = 0 if self.fw_polarity else 1             # the driver turns it round
        self.shift = self.rdb(hw + 1)
        self.fw_base = self.rd(hw + 4)
        self.base = self.fw_base - GREBE_REMAP_OFFSET
        w = [self.rd(hw + 8 + 4 * i) for i in range(6)]     # six pairs of 16-bit offsets
        pair = lambda v: (v & 0xFFFF, v >> 16)
        self.intgr, self.intcr, self.intmr, self.intsr, self.intmsr, self.issr = map(pair, w)
        self.payload = self.rdb(domain + 70)
        self.flags = [self.rdb(self.channels + 16 * i + 1) for i in range(self.n_ch)]
        self.queues = [self.rd(self.channels + 16 * i + 4) for i in range(self.n_ch)]
        self.task_info = self.rd(fw + 116)
        self.dl_warn_us = self.rd(self.task_info + 8)
        self.tstamp = self.rd(fw + 104)
        self.log_rear, self.log_front, self.log_data = (self.rd(fw + o) for o in (24, 28, 32))
        self.log_entry_size, self.log_entry_len = self.rd(fw + 36), self.rd(fw + 40)
        raw = b"".join(struct.pack("<I", self.rd(fw + 44 + 4 * i)) for i in range(13))
        self.version = raw[1:26].split(b"\0")[0].decode()

    # esca_ipc_hw.h
    def gen_irq(self, ch):
        self.q.writel(self.base + self.intgr[1 - self.pol], (1 << ch) << (self.shift * self.pol))

    def pend(self):
        return self.q.readl(self.base + self.intsr[self.pol]) >> (self.shift * (1 - self.pol))

    def clr_irq(self, bits):
        self.q.writel(self.base + self.intcr[self.pol], bits << (self.shift * (1 - self.pol)))

    def set_msg(self, msg):
        mine, yours = self.base + self.issr[1 - self.pol], self.base + self.issr[self.pol]
        for i in range(self.payload):
            self.q.writel(mine + 4 * i, 0)
            self.q.writel(yours + 4 * i, 0)
        for i in range(self.payload):
            self.q.writel(mine + 4 * i, msg[i])

    def get_msg(self):
        yours = self.base + self.issr[self.pol]
        return [self.q.readl(yours + 4 * i) for i in range(self.payload)]

    def tx(self, ch, cmd, timeout=TIMEOUT):
        """esca_ipc_tx(): returns the address of the response object in the SRAM"""
        self.set_msg(cmd)
        self.gen_irq(ch)
        end = time.time() + timeout
        while hdist(self.get_msg()[3], IRQ_RESPONDED) > 2:
            if time.time() > end:
                raise Timeout("%s: no IRQ_RESPONDED on channel %d" % (self.name, ch))
        data = self.get_msg()
        if not self.ptr_ok(data[0]):
            raise Timeout("%s: bad response address 0x%x" % (self.name, data[0]))
        return data[0]

    def rx_sync(self, resp, mark=True, timeout=TIMEOUT):
        """esca_ipc_rx_sync()"""
        end = time.time() + timeout
        while hdist(self.rd(resp + 40), SLAVE_RESPONDED) > 2:
            if time.time() > end:
                raise Timeout("%s: no SLAVE_RESPONDED" % self.name)
        data = [self.rd(resp + 16 + 4 * i) for i in range(self.payload)]
        if mark:
            self.wr(resp + 44, MASTER_RECEIVED)
        return data

    def send(self, ch, cmd, mark=True):
        """esca_ipc_send_data() on a channel without IPCF_ASYNC"""
        cmd = list(cmd)
        if ch >= self.n_ch:                                 # the number travels in the command
            cmd[0] = (cmd[0] & ~(0x1F << 16)) | ((ch & 0x1F) << 16)
            ch = 0
        return self.rx_sync(self.tx(ch, cmd), mark)

    def rx_async(self, ch):
        """esca_ipc_rx_async(): empty the queue of a channel"""
        rq = self.queues[ch]
        self.wr(rq + 16 + 4, 1)                             # lock.flags[1]: the AP's
        self.wr(rq + 24, 0)                                 # lock.turn: the firmware's
        end = time.time() + TIMEOUT
        while self.rd(rq + 16) and self.rd(rq + 24) == 0:
            if time.time() > end:
                raise Timeout("%s: queue lock" % self.name)
        try:
            n = self.rd(rq + 8)
            if n > self.rd(rq + 12):
                raise Timeout("%s: num_entries %d over max_entries" % (self.name, n))
            out, addrs, val = [], [], self.rd(rq + 0)
            for _ in range(n):
                if val == rq or not self.ptr_ok(val):
                    raise Timeout("%s: queue list broken at 0x%x" % (self.name, val))
                out.append([self.rd(val + 16 + 4 * i) for i in range(self.payload)])
                addrs.append(val)
                val = self.rd(val + 0)
            if n:
                self.wr(rq + 8, 0)
                self.wr(rq + 4, rq)
                self.wr(rq + 0, rq)
                for a in addrs:
                    self.wr(a + 44, MASTER_RECEIVED)
            return out
        finally:
            self.wr(rq + 16 + 4, 0)

    def busy(self, ch):
        return self.rdb(self.channels + 16 * ch + 12)

    def log(self):
        """esca_log_print(): the entries between the AP's index and the firmware's"""
        front, rear, out = self.rd(self.log_front), self.rd(self.log_rear), []
        while rear != front:
            e = self.log_data + self.log_entry_size * rear
            text = struct.pack("<II", self.rd(e + 4), self.rd(e + 8)).split(b"\0")[0].decode()
            out.append((self.rd(e), text, self.rd(e + 12)))
            rear = 0 if rear + 1 == self.log_entry_len else rear + 1
            self.wr(self.log_rear, rear)
        return out


def start(q, layer, image):
    run = PMU + layer.run
    q.writel(run, 0)
    wait_for(lambda: q.readl(run + 4) == 0)
    q.write(layer.sram, image)
    q.writel(layer.mbox + 0x20, 0xFFFF)      # INTCR1: no request left over from before
    q.writel(run, 1)

    def booted():
        # the firmware fills in where its log is, then writes the first entry
        front = layer.rd(layer.initdata + 28)
        return q.readl(run + 4) == 1 and front != 0 and layer.rd(front) >= 1
    return wait_for(booted)


def test_layer(q, name, image, rounds):
    L = Layer(q, name)
    n = lambda s: "%s: %s" % (name, s)

    check(n("firmware starts and writes its first log entry"), start(q, L, image))
    L.probe()
    check(n("pointer check range from the framework's debug data"),
          L.sec_size > 0 and L.sec_size + L.nsec_size == L.sram_size,
          "0x%x + 0x%x" % (L.sec_size, L.nsec_size))
    check(n("struct esca_framework: tables inside the range"),
          all(L.ptr_ok(v) for v in (L.plugins, L.domain, L.channels, L.task_info, L.tstamp,
                                    L.log_data, L.log_front, L.log_rear))
          and L.rd(L.initdata + 4) == L.num_plugins, "version '%s'" % L.version)
    check(n("mailbox from the firmware's table is the machine's"),
          L.base == L.mbox and L.fw_polarity == 1 and L.shift == 16 and L.payload == 4,
          "0x%x, registers to the AP +0x%x, from the AP +0x%x" % (L.base, L.issr[L.pol],
                                                               L.issr[1 - L.pol]))
    check(n("channels"), L.n_ch == L.num_ch and L.flags[0] == IPCF_DYNRESP | IPCF_VIRT
          and all(bool(f & IPCF_ASYNC) == L.ptr_ok(qa) for f, qa in zip(L.flags, L.queues)),
          "flags " + " ".join("%02x" % f for f in L.flags))
    check(n("response timeout from the firmware (2 x dl_warn_us)"),
          0 < L.dl_warn_us <= 2000000, "%d ms" % (L.dl_warn_us * 2 // 1000))
    log = L.log()
    check(n("log: BOOT"), len(log) == 1 and log[0][1] == "BOOT", str(log[:2]))

    # loopback on the FRAMEWORK channel, the way debug_ipc_loopback_test_get() sends it
    t0 = q.readl(TICK)
    r = L.send(L.framework_ch, [TEST | (3 << 26), 0x12345678, 0, 0])
    t1 = q.readl(TICK)
    check(n("TEST: words come back, id field kept"),
          (r[0] >> 26) & 7 == 3 and r[0] & TEST and r[1] == 0x12345678, "0x%08x" % r[0])
    check(n("TEST: request number and RTC tick from the firmware"),
          r[2] == 1 and t0 <= r[3] <= t1, "%d, tick %d in [%d, %d]" % (r[2], r[3], t0, t1))
    t = time.time()
    seq = [L.send(L.framework_ch, [TEST, i, 0, 0]) for i in range(rounds)]
    dt = time.time() - t
    check(n("%d round trips without a timeout" % rounds),
          all(s[1] == i and s[2] == i + 2 for i, s in enumerate(seq)),
          "%.0f us each through qtest" % (dt / rounds * 1e6))
    check(n("no request left pending"), L.busy(0) == 0)

    r = L.send(L.absent_ch, [0x55, 0x1111, 0, 0])
    check(n("request for a plugin that is not there: ERR_NOPLUGIN"), r[1] == ERR_NOPLUGIN,
          "channel %d" % L.absent_ch)
    r = L.send(L.framework_ch, [0x40, 0, 0, 0])
    check(n("unknown framework command: ERR_REJECTED"), r[1] == ERR_REJECTED)

    # a real channel that answers with an interrupt
    L.clr_irq(0xFFFF)
    resp = L.tx(L.irqsync_ch, [1, 2, 3, 4])
    r = L.rx_sync(resp)
    got = wait_for(lambda: L.pend() == 1 << L.irqsync_ch, 1.0)
    check(n("channel %d answers and raises its interrupt" % L.irqsync_ch),
          got and r[1] == ERR_NOPLUGIN, "pending 0x%x" % L.pend())
    L.clr_irq(L.pend())
    check(n("interrupt cleared"), L.pend() == 0)

    # responses the AP does not mark are taken back when the pool is used up
    for i in range(60):
        L.send(L.framework_ch, [TEST, i, 0, 0], mark=False)
    r = L.send(L.framework_ch, [TEST, 0xABCD, 0, 0])
    check(n("60 unmarked responses do not block the firmware"), r[1] == 0xABCD)

    # a message of the firmware's own on a queued channel
    r = L.send(L.framework_ch, [TEST, TEST_NOTIFY, L.noti_ch, 0xC0FFEE])
    got = wait_for(lambda: L.pend() == 1 << L.noti_ch, 1.0)
    msgs = L.rx_async(L.noti_ch)
    check(n("notification on channel %d through its queue" % L.noti_ch),
          r[1] == 0 and got and len(msgs) == 1 and msgs[0][:2] == [TEST_NOTIFY, 0xC0FFEE],
          "pending 0x%x, %d message(s)" % (L.pend(), len(msgs)))
    L.clr_irq(L.pend())
    for i in range(3):
        L.send(L.framework_ch, [TEST, TEST_NOTIFY, L.noti_ch, 100 + i])
    msgs = L.rx_async(L.noti_ch)
    check(n("three notifications come out in order"), [m[1] for m in msgs] == [100, 101, 102])
    ret = [L.send(L.framework_ch, [TEST, TEST_NOTIFY, L.noti_ch, i])[1] for i in range(11)]
    msgs = L.rx_async(L.noti_ch)
    check(n("queue full: 8 kept, the rest refused, the firmware goes on"),
          [m[1] for m in msgs] == list(range(8)) and L.rx_async(L.noti_ch) == []
          and ret[:8] == [0] * 8 and all(ret[8:]), "%d kept of 11" % len(msgs))
    L.clr_irq(L.pend())
    r = L.send(L.framework_ch, [TEST, TEST_NOTIFY, L.irqsync_ch, 0])
    check(n("notification on a channel without a queue is refused"), r[1] != 0)

    # a request on a queued channel: acknowledged at once, answered through the queue
    L.tx(L.async_ch, [0x77, 0x2222, 0, 0])
    got = wait_for(lambda: L.pend() & (1 << L.async_ch), 1.0)
    msgs = L.rx_async(L.async_ch)
    check(n("request on queued channel %d answered through the queue" % L.async_ch),
          bool(got) and len(msgs) == 1 and msgs[0][0] == 0x77 and msgs[0][1] == ERR_NOPLUGIN)
    L.clr_irq(L.pend())

    L.send(L.framework_ch, [PROF_START, 0, 0, 0])
    on = L.rdb(L.initdata + 112)
    r = L.send(L.framework_ch, [PROF_END, 0, 0, 0])
    check(n("task profile flag follows the commands"),
          on == 1 and L.rdb(L.initdata + 112) == 0 and r[0] & PROF_END)
    return L


def burn(qemu, extra, image, shift, rounds):
    """Start a machine whose sub-system cores run at speed step @shift (None: the machine's
    default) and let the PHY firmware count @rounds loop rounds: (RTC ticks by the firmware's
    own reading, seconds on the host)."""
    opt = [] if shift is None else ["-machine", "subsys-speed-shift=%d" % shift]
    q = QTest(qemu, extra + opt)
    try:
        L = Layer(q, "phy0")
        if not start(q, L, image):
            raise Timeout("firmware did not start at speed step %s" % shift)
        L.probe()
        t = time.time()
        r = L.tx(0, [TEST | (L.framework_ch << 16), TEST_BURN, rounds, 0])
        ticks = L.rx_sync(r, timeout=20.0)[1]
        return ticks, time.time() - t
    finally:
        q.close()


def test_speed(qemu, extra, image):
    """The speed step of the cores: the same loop at full speed, at the default step and at
    two steps set by hand. Each is the shortest of three runs: one run of 40 ms can fall into a
    moment in which the host is slower."""
    best = lambda shift: min(burn(qemu, extra, image, shift, rounds) for _ in range(3))
    ticks, _ = burn(qemu, extra, image, 0, 2000000)
    rounds = max(2000000, int(2000000 * 1300 / max(ticks, 1)))     # about 40 ms at full speed
    full, _ = best(0)
    res = {s: best(s) for s in (None, 3, 1)}
    ms = lambda t: t * 30.517 / 1000
    ratio = {s: res[s][0] / max(full, 1) for s in res}
    # the pacing sleeps for the time the core ran, times 2^n - 1; a thread that mostly sleeps
    # also runs slower on the host, so the result is above 2^n rather than below
    check("speed step 3 (512 MHz): the loop takes about 8 times as long",
          6.0 <= ratio[3] <= 14.0,
          "%.0f ms at full speed, %.0f ms, factor %.1f" % (ms(full), ms(res[3][0]), ratio[3]))
    check("speed step 1 (2 GHz): about twice as long", 1.6 <= ratio[1] <= 3.2,
          "%.0f ms, factor %.1f" % (ms(res[1][0]), ratio[1]))
    check("the machine's default is step 3", 0.7 <= ratio[None] / ratio[3] <= 1.4,
          "%.0f ms, factor %.1f" % (ms(res[None][0]), ratio[None]))
    check("the firmware's ticks agree with the host's clock",
          0.8 <= ms(res[3][0]) / 1000 / res[3][1] <= 1.05,
          "%.0f ms against %.0f ms" % (ms(res[3][0]), res[3][1] * 1000))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--qemu", required=True)
    ap.add_argument("--phy0", required=True)
    ap.add_argument("--app", required=True)
    ap.add_argument("--rounds", type=int, default=200)
    args, extra = ap.parse_known_args()
    images = {"phy0": open(args.phy0, "rb").read(), "app": open(args.app, "rb").read()}
    test_speed(args.qemu, extra, images["phy0"])
    q = QTest(args.qemu, extra)
    try:
        layers = {name: test_layer(q, name, images[name], args.rounds) for name in ("phy0", "app")}

        # STOP, as the driver sends it to both layers before a reboot (APP first)
        for name in ("app", "phy0"):
            L = layers[name]
            r = L.send(L.framework_ch, [STOP, 0, 0, 0])
            stopped = False
            try:
                L.tx(0, [TEST | (L.framework_ch << 16), 0, 0, 0], timeout=0.3)
            except Timeout:
                stopped = True
            check("%s: STOP is answered, nothing after it" % name, bool(r[0] & STOP) and stopped)
            log = L.log()
            check("%s: log: STOP" % name, [e[1] for e in log] == ["STOP"], str(log))

        # a stopped layer starts again when the AP loads it and takes it through reset
        L = layers["phy0"]
        ok = start(q, L, images["phy0"])
        r = L.send(L.framework_ch, [TEST, 7, 0, 0])
        check("phy0: loaded and released again, it answers", ok and r[1:3] == [7, 1],
              "started %s, answer %s" % (ok, r))
        A = layers["app"]
        stopped = False
        try:
            A.tx(0, [TEST | (A.framework_ch << 16), 0, 0, 0], timeout=0.2)
        except Timeout:
            stopped = True
        check("app: still stopped (the layers are separate)",
              q.readl(PMU + A.run + 4) == 1 and stopped)

        # STOP_WDT: answered, then the firmware resets the system
        r = L.send(L.framework_ch, [STOP_WDT, 0, 0, 0])
        reset = wait_for(lambda: q.readl(PMU + RST_STAT) & SWRESET, 2.0)
        off = wait_for(lambda: q.readl(PMU + L.run + 4) == 0 and q.readl(PMU + A.run + 4) == 0,
                       2.0)
        check("phy0: STOP_WDT is answered and the system is reset",
              bool(r[0] & STOP_WDT) and bool(reset) and off,
              "answer 0x%08x, RST_STAT 0x%08x, cores running %d %d"
              % (r[0], q.readl(PMU + RST_STAT), q.readl(PMU + L.run + 4),
                 q.readl(PMU + A.run + 4)))
    finally:
        q.close()
    print("%d passed, %d failed" % (results.count(True), results.count(False)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
