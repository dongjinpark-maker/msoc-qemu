#!/usr/bin/env python3
"""Sample where every CPU of a running msoc guest is, through QEMU's gdb stub.

The stub is enabled with QEMU_GDB=<port> in scripts/qemu-wrap/config.sh (read at every QEMU
start). The machine is stopped for a moment per sample, all CPUs are read, and it runs on.

Usage: scripts/cpu_pcs.py <port> [samples] [interval_s] [--elf <elf> ...] [--vbar-sym <sym>]
                          [--frames <n>]
  QEMU stops the machine when the debugger connects and leaves it stopped when the
  connection closes; the script continues it before it exits (also on Ctrl-C and SIGTERM).
  Prints one line per CPU and sample: CPU, exception level, PC, LR, and VBAR_EL1; then a
  count per PC. --elf (repeatable): the PCs of EL1 CPUs whose VBAR_EL1 points at that
  ELF's vector table (the bytes there are the ELF's) are given as symbol+offset. For an ASLR
  kernel such as Trusty (the TEE, or a Trusty VM) the load offset is VBAR_EL1 minus the
  vector table symbol (arm64_exception_base by default). --frames n follows n frame
  records (x29) for those CPUs.
"""
import argparse
import collections
import re
import signal
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MASK64 = (1 << 64) - 1
LLVM = sorted((ROOT / "src/trusty/prebuilts/clang/host/linux-x86").glob("clang-r*/bin"))


class Gdb:
    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=60)
        self.buf = b""

    def send(self, data):
        data = data.encode()
        self.s.sendall(b"$" + data + b"#" + b"%02x" % (sum(data) & 0xff))

    def cmd(self, data):
        self.send(data)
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

    def drain(self, quiet=0.5):
        """Acknowledge and drop the packets the stub sends without being asked."""
        self.s.settimeout(quiet)
        try:
            while True:
                d = self.s.recv(65536)
                if not d:
                    raise SystemExit("the gdb stub closed the connection")
                self.buf += d
        except socket.timeout:
            pass
        finally:
            self.s.settimeout(60)
        n = self.buf.count(b"#")
        self.s.sendall(b"+" * n)
        self.buf = b""

    def stop(self):
        self.s.sendall(b"\x03")
        return self.recv()

    def cont(self):
        self.send("c")

    def threads(self):
        out = []
        r = self.cmd("qfThreadInfo")
        while r.startswith("m"):
            out += r[1:].split(",")
            r = self.cmd("qsThreadInfo")
        return out

    def select(self, tid):
        return self.cmd("Hg%s" % tid) == "OK"

    def regs(self):
        raw = bytes.fromhex(self.cmd("g")[:(33 * 8 + 4) * 2])
        return list(struct.unpack("<33Q", raw[:264])), struct.unpack("<I", raw[264:268])[0]

    def reg(self, n):
        r = self.cmd("p%x" % n)
        if not r or r.startswith("E"):
            return None
        return int.from_bytes(bytes.fromhex(r), "little")

    def mem64(self, addr):
        r = self.cmd("m%x,8" % addr)
        if not r or r.startswith("E"):
            return None
        return struct.unpack("<Q", bytes.fromhex(r))[0]

    def xml(self, name):
        out, off = "", 0
        while True:
            r = self.cmd("qXfer:features:read:%s:%x,%x" % (name, off, 0x3000))
            if not r or r[0] not in "lm":
                return out
            out += r[1:]
            off += len(r) - 1
            if r[0] == "l":
                return out

    def sysreg_numbers(self):
        """name -> register number, from the target description."""
        top = self.xml("target.xml")
        names = {}
        for inc in re.findall(r'<xi:include href="([^"]+)"', top) or []:
            regnum = None
            for m in re.finditer(r'<reg ([^>]*)>', self.xml(inc)):
                a = dict(re.findall(r'(\w+)="([^"]*)"', m.group(1)))
                if "regnum" in a:
                    regnum = int(a["regnum"])
                elif regnum is not None:
                    regnum += 1
                if regnum is not None:
                    names[a.get("name", "").upper()] = regnum
        return names


def symbolizer(elf):
    nm = next((p / "llvm-nm" for p in LLVM if (p / "llvm-nm").exists()), "llvm-nm")
    syms = []
    for line in subprocess.run([str(nm), "-n", "--demangle", elf], capture_output=True,
                               text=True).stdout.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[1] in "TtWw" and parts[0].strip():
            syms.append((int(parts[0], 16), parts[2]))
    addrs = [a for a, _ in syms]

    def lookup(addr):
        import bisect
        i = bisect.bisect_right(addrs, addr) - 1
        if i < 0:
            return "?"
        name = syms[i][1]
        name = re.sub(r"::h[0-9a-f]{16}$", "", name)
        return "%s+0x%x" % (name[-110:], addr - syms[i][0])

    return syms, lookup


def elf_reader(elf):
    """Bytes of the ELF's loaded segments by link address: read(addr, n) or None."""
    data = Path(elf).read_bytes()
    phoff, = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    segs = []
    for i in range(phnum):
        p_type, _, p_offset, p_vaddr, _, p_filesz = struct.unpack_from(
            "<IIQQQQ", data, phoff + i * phentsize)
        if p_type == 1:   # PT_LOAD
            segs.append((p_vaddr, p_offset, p_filesz))

    def read(addr, n):
        for vaddr, off, size in segs:
            if vaddr <= addr and addr + n <= vaddr + size:
                return data[off + addr - vaddr:off + addr - vaddr + n]
        return None

    return read


def main():
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    ap = argparse.ArgumentParser()
    ap.add_argument("port", type=int)
    ap.add_argument("samples", type=int, nargs="?", default=1)
    ap.add_argument("interval", type=float, nargs="?", default=0.5)
    ap.add_argument("--elf", action="append", default=[])
    ap.add_argument("--vbar-sym", default="arm64_exception_base")
    ap.add_argument("--frames", type=int, default=0)
    a = ap.parse_args()

    g = Gdb(a.port)
    # QEMU stops the machine when a debugger connects (and does not resume it when the
    # connection closes), and may send a stop packet of its own for that: drop what comes
    # by itself, then ask for the stop reason instead of interrupting
    g.drain()
    g.cmd("?")
    tids = g.threads()
    sysregs = g.sysreg_numbers()
    vbar_n = sysregs.get("VBAR_EL1")
    images = []   # (name, vector table address, lookup, reader)
    for elf in a.elf:
        syms, lookup = symbolizer(elf)
        vec = next((addr for addr, n in syms if n == a.vbar_sym), None)
        if vec is None:
            raise SystemExit("no symbol %s in %s" % (a.vbar_sym, elf))
        images.append((Path(elf).parent.name, vec, lookup, elf_reader(elf)))
    known = {}   # vbar -> image

    def image_of(vbar, pc):
        """The image whose code is running: with ASLR the load offset is VBAR_EL1 minus the
        vector table's link address. Builds of the same kernel share the vector table, so
        the image is the one whose bytes at the PC (and at the vector table) are those in
        memory (read through the selected CPU)."""
        if vbar in known:
            return known[vbar]
        for name, vec, lookup, read in images:
            slide = (vbar - vec) & MASK64
            want = read((pc - slide) & MASK64, 16)
            if want is None or read(vec, 0x40) is None:
                continue
            mem_pc, mem_vec = g.cmd("m%x,10" % pc), g.cmd("m%x,40" % vbar)
            if mem_pc.startswith("E") or mem_vec.startswith("E"):
                continue
            if bytes.fromhex(mem_pc) == want and bytes.fromhex(mem_vec) == read(vec, 0x40):
                known[vbar] = (name, slide, lookup)
                return known[vbar]
        return None
    counts = collections.Counter()
    try:
        for n in range(a.samples):
            if n:
                g.cont()
                time.sleep(a.interval)
                g.stop()
            for tid in tids:
                if not g.select(tid):
                    continue
                r, cpsr = g.regs()
                el = (cpsr >> 2) & 3
                pc, lr = r[32], r[30]
                vbar = g.reg(vbar_n) if vbar_n is not None else None
                where = ""
                img = image_of(vbar, pc) if vbar is not None and el == 1 else None
                if img:
                    name, slide, lookup = img

                    def sym(addr):
                        # return addresses may carry a pointer authentication code
                        return lookup(((addr | 0xffff000000000000) - slide) & MASK64)

                    where = "  [%s] %s  <- %s" % (name, sym(pc), sym(lr))
                    fp = r[29]
                    for _ in range(a.frames):
                        nfp, ret = g.mem64(fp), g.mem64(fp + 8)
                        if not nfp or not ret:
                            break
                        where += "  <- " + sym(ret)
                        fp = nfp
                    counts["[%s] %s" % (name, sym(pc))] += 1
                else:
                    counts["cpu%s EL%d" % (tid, el)] += 1
                print("s%-3d cpu%-2s EL%d pc=%016x lr=%016x vbar=%s%s" % (
                    n, tid, el, pc, lr, "%x" % vbar if vbar is not None else "-", where))
            sys.stdout.flush()
    finally:
        g.cont()
    print("== counts")
    for k, v in counts.most_common(40):
        print("%5d  %s" % (v, k))


if __name__ == "__main__":
    main()
