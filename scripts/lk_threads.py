#!/usr/bin/env python3
"""List the threads of a running LK/Trusty kernel (the TEE or a Trusty VM) through QEMU's
gdb stub, with where each one is: the state, priority and name, and a backtrace from the
saved context (or from the CPU registers for a thread that is running).

Usage: scripts/lk_threads.py <port> <elf> [--frames n]
  The stub is enabled with QEMU_GDB=<port> in scripts/qemu-wrap/config.sh. The machine is
  stopped while the list is read and continued afterwards. A CPU that runs the kernel of
  <elf> (EL1 or EL0, VBAR_EL1 at its vector table) is needed to read its memory: the
  script stops the machine up to 50 times, 0.2 s apart, until it finds one.
  Struct offsets come from the ELF's DWARF (llvm-dwarfdump of the Trusty prebuilts).
"""
import argparse
import re
import signal
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import cpu_pcs  # noqa: E402

STATES = {0: "SUSPENDED", 1: "READY", 2: "RUNNING", 3: "BLOCKED", 4: "SLEEPING", 5: "DEATH"}
THREAD_MAGIC = int.from_bytes(b"thrd", "big")


def dwarf_members(elf, struct):
    """member name -> offset of the first definition of `struct` in the ELF's DWARF."""
    dd = next((p / "llvm-dwarfdump" for p in cpu_pcs.LLVM if (p / "llvm-dwarfdump").exists()),
              "llvm-dwarfdump")
    out = subprocess.run([str(dd), "--name=" + struct, "--show-children", elf],
                         capture_output=True, text=True).stdout
    members, name, started = {}, None, False
    for line in out.splitlines():
        if "DW_TAG_structure_type" in line:
            if started and members:
                break
            started = True
            continue
        m = re.search(r'DW_AT_name\s+\("([^"]+)"\)', line)
        if m:
            name = m.group(1)
        m = re.search(r"DW_AT_data_member_location\s+\((0x[0-9a-f]+)\)", line)
        if m and name:
            members[name] = int(m.group(1), 16)
    return members


def main():
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    ap = argparse.ArgumentParser()
    ap.add_argument("port", type=int)
    ap.add_argument("elf")
    ap.add_argument("--frames", type=int, default=12)
    a = ap.parse_args()

    syms, lookup = cpu_pcs.symbolizer(a.elf)
    by_name = {n: addr for addr, n in syms}
    nm = next((p / "llvm-nm" for p in cpu_pcs.LLVM if (p / "llvm-nm").exists()), "llvm-nm")
    data_syms = {}
    for line in subprocess.run([str(nm), a.elf], capture_output=True, text=True).stdout.splitlines():
        parts = line.split(" ", 2)
        if len(parts) == 3 and parts[0].strip():
            data_syms[parts[2]] = int(parts[0], 16)
    vec = by_name["arm64_exception_base"]
    read = cpu_pcs.elf_reader(a.elf)
    th = dwarf_members(a.elf, "thread")
    arch = dwarf_members(a.elf, "arch_thread")
    csf = dwarf_members(a.elf, "context_switch_frame")
    off_sp = th["arch"] + arch["sp"]

    g = cpu_pcs.Gdb(a.port)
    g.drain()
    g.cmd("?")
    try:
        tids = g.threads()
        vbar_n = g.sysreg_numbers()["VBAR_EL1"]
        found = None
        for attempt in range(50):
            if attempt:
                g.cont()
                time.sleep(0.2)
                g.stop()
            for tid in tids:
                g.select(tid)
                r, cpsr = g.regs()
                el = (cpsr >> 2) & 3
                if el > 1:
                    continue
                vbar = g.reg(vbar_n)
                slide = (vbar - vec) & cpu_pcs.MASK64
                mem = g.cmd("m%x,40" % vbar)
                if mem.startswith("E") or bytes.fromhex(mem) != read(vec, 0x40):
                    continue
                # the same LK code in another image has the same vector table: check a
                # function of this image too
                probe = by_name["thread_resched"]
                mem = g.cmd("m%x,20" % ((probe + slide) & cpu_pcs.MASK64))
                if mem.startswith("E") or bytes.fromhex(mem) != read(probe, 0x20):
                    continue
                found = (tid, r, el, slide)
                break
            if found:
                break
        if not found:
            raise SystemExit("no CPU runs the kernel of %s" % a.elf)
        tid, regs, el, slide = found

        def rd(addr):
            return g.mem64((addr + slide) & cpu_pcs.MASK64)

        def rd_abs(addr):
            return g.mem64(addr)

        def sym(addr):
            return lookup(((addr | 0xffff000000000000) - slide) & cpu_pcs.MASK64)

        def backtrace(fp, n):
            out = []
            for _ in range(n):
                if not fp:
                    break
                nfp, ret = rd_abs(fp), rd_abs(fp + 8)
                if not ret:
                    break
                out.append(sym(ret))
                fp = nfp
            return out

        print("cpu thread %s, EL%d, pc %s, load offset %#x" % (tid, el, sym(regs[32]), slide))
        head = (data_syms["thread_list"] + slide) & cpu_pcs.MASK64
        node = rd_abs(head + 8)   # list_node: prev, next
        seen = 0
        while node and node != head and seen < 200:
            t = node - th["thread_list_node"]
            seen += 1
            magic = g.cmd("m%x,4" % (t + th["magic"]))
            if magic.startswith("E") or int.from_bytes(bytes.fromhex(magic), "little") != THREAD_MAGIC:
                print("  bad thread at %#x" % t)
                break
            word = bytes.fromhex(g.cmd("m%x,8" % (t + th["priority"])))
            prio, state = int.from_bytes(word[:4], "little", signed=True), int.from_bytes(word[4:], "little")
            name = bytes.fromhex(g.cmd("m%x,20" % (t + th["name"]))).split(b"\0")[0].decode(
                errors="replace")
            wq = rd_abs(t + th["blocking_wait_queue"])
            line = "%-24s %-9s prio %2d" % (name, STATES.get(state, state), prio)
            if state == 2:
                bt = [sym(regs[32]), sym(regs[30])] + backtrace(regs[29], a.frames)
            else:
                sp = rd_abs(t + off_sp)
                bt = [sym(rd_abs(sp + csf["lr"]))] + backtrace(rd_abs(sp + csf["r29"]), a.frames)
            if wq and state == 3:
                line += " wait_queue %#x" % wq
            print(line)
            for f in bt:
                print("      " + f)
            node = rd_abs(node + 8)
    finally:
        g.cont()


if __name__ == "__main__":
    main()
