#!/usr/bin/env python3
"""
Registers of the wrapped keys of FMP (machine/hw/arm/msoc_ufs.c), step by step as the UFS
driver uses them, without a guest: QEMU's qtest interface.

Usage: tests/fmp/fmp_regs_test.py [qemu-system-aarch64]
"""
import os
import re
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fmp_kw

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "../..")
QEMU = sys.argv[1] if len(sys.argv) > 1 else ROOT + "/build/qemu/qemu-system-aarch64"
KW, HCI, FMP = 0x38021000, 0x38100000, 0x381b0000
HCE, CCAP, CRYPTOCAP, CFG = HCI + 0x34, HCI + 0x100, HCI + 0x104, HCI + 0x2000
SW_RST = HCI + 0x1150
MODE, CONTROL, KEYVALID, TAGABORT, PBKABORT = (FMP + 0xa000 + x for x in (0, 8, 12, 16, 20))
CFGE = 1 << 31
bad = 0


class Machine:
    def __init__(self, opts):
        env = dict(os.environ, LD_LIBRARY_PATH=ROOT + "/cf/hostlibs/root/usr/lib/x86_64-linux-gnu")
        self.p = subprocess.Popen(
            [QEMU, "-M", "msoc," + opts, "-cpu", "max", "-display", "none", "-nodefaults",
             "-m", "1G", "-accel", "qtest", "-qtest", "stdio", "-d", "unimp,guest_errors",
             "-D", "/dev/stderr"],
            env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True)

    def cmd(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        while True:
            answer = self.p.stdout.readline()
            if not answer:
                sys.exit("QEMU ended: " + self.p.stderr.read()[-500:])
            if answer.startswith(("OK", "FAIL", "ERR")):
                return answer.split()

    def w(self, addr, value):
        self.cmd(f"writel {addr:#x} {value:#x}")

    def r(self, addr):
        return int(self.cmd(f"readl {addr:#x}")[1], 0)

    def end(self):
        """the log"""
        self.p.stdin.close()
        self.p.terminate()
        log = self.p.stderr.read()
        self.p.wait()
        # without qtest's own record of the commands
        return "\n".join(x for x in log.splitlines() if not re.match(r"\[[RSI] ", x))


def check(name, got, want):
    global bad
    ok = got == want
    bad += not ok
    print(f"{'PASS' if ok else 'FAIL'}  {name}" + ("" if ok else f": {got!r}, not {want!r}"))


def words(b):
    return struct.unpack(f"<{len(b) // 4}I", b)


def set_wrapping_key(m, key, iv, valid=1):
    for i, v in enumerate(words(key)):
        m.w(KW + i * 4, v)
    for i, v in enumerate(words(iv)):
        m.w(KW + 0x20 + i * 4, v)
    m.w(KW + 0x30, valid)


def program(m, slot, blob):
    """fmp_program_key() of the driver up to the key status; returns its bit"""
    m.w(CFG + slot * 0x80 + 64, 0)
    k = words(blob[:80])
    for i in range(8):
        m.w(FMP + 0x8000 + slot * 0x80 + (i + 8) * 4, k[i])
        m.w(FMP + 0x8000 + slot * 0x80 + i * 4, k[i + 8])
    for i in range(4):
        m.w(FMP + 0x8040 + slot * 0x80 + i * 4, k[16 + i])
    m.w(CONTROL, 1 << slot)
    return m.r(KEYVALID) >> slot & 1


PBK, IV, SECRET_KEY = bytes(range(1, 33)), bytes(range(0x40, 0x4c)), bytes(range(0x80, 0xa0))
good = fmp_kw.eph_blob(bytes(range(32)), PBK, IV, SECRET_KEY)
other = fmp_kw.eph_blob(bytes(range(1, 33)), PBK, IV, SECRET_KEY)

m = Machine("secure=off,ufs=on,subsys=off")
check("two capabilities, both AES-256-XTS with 4096 bytes",
      (m.r(CCAP) & 0xff, m.r(CRYPTOCAP), m.r(CRYPTOCAP + 4)), (2, 0x30800, 0x30800))
m.w(MODE, 0)
check("no wrapping key: no key", program(m, 3, good), 0)
check("  PBKABORT, not TAGABORT", (m.r(PBKABORT), m.r(TAGABORT)), (1, 0))
m.w(PBKABORT, 1)
check("  PBKABORT cleared by 1", m.r(PBKABORT), 0)
set_wrapping_key(m, PBK, IV)
check("wrapping key cannot be read", [m.r(KW + i * 4) for i in range(11)], [0] * 11)
check("VALID can", m.r(KW + 0x30), 1)
check("key unwrapped", program(m, 3, good), 1)
check("  before the slot is enabled", m.r(CFG + 3 * 0x80 + 64), 0)
check("wrapped key cannot be read", m.r(FMP + 0x8000 + 3 * 0x80), 0)
m.w(CFG + 3 * 0x80 + 64, CFGE | 1 << 8 | 8)
check("  still there when it is", m.r(KEYVALID), 1 << 3)
check("a second slot", (program(m, 31, other), m.r(KEYVALID)), (1, 1 << 31 | 1 << 3))
for name, at in ("key", 5), ("key, second half", 40), ("tag", 70):
    b = bytearray(good)
    b[at] ^= 1
    check(f"one bit of the {name} changed: refused", program(m, 3, bytes(b)), 0)
    check("  TAGABORT of this slot", (m.r(TAGABORT), m.r(PBKABORT)), (1 << 3, 0))
    m.w(TAGABORT, 1 << 3)
check("  cleared by 1", m.r(TAGABORT), 0)
check("  the other slot has its key", m.r(KEYVALID), 1 << 31)
check("the wrapping key of another boot: refused",
      (set_wrapping_key(m, PBK[::-1], IV), program(m, 3, good))[1], 0)
m.w(TAGABORT, 1 << 3)
m.w(KW, 5)
check("a write to the wrapping key clears VALID", m.r(KW + 0x30), 0)
set_wrapping_key(m, PBK, IV)
m.w(HCE, 1)
program(m, 3, good)
m.w(HCE, 0)
check("controller off: slots empty, wrapping key kept", (m.r(KEYVALID), m.r(KW + 0x30)), (0, 1))
check("  unwraps before the controller is on again", program(m, 3, good), 1)
m.w(SW_RST, 3)
check("software reset: the same", (m.r(KEYVALID), m.r(KW + 0x30)), (0, 1))
program(m, 3, good)
m.w(MODE, 1)
check("raw mode: slots empty", m.r(KEYVALID), 0)
m.w(CONTROL, 1 << 3)
check("  nothing is unwrapped", m.r(KEYVALID), 0)
for i in range(16):
    m.w(CFG + i * 4, i + 1)
m.w(CFG + 64, CFGE | 8)
check("  a key from software", m.r(KEYVALID), 1)
m.w(MODE, 0)
for i in range(16):
    m.w(CFG + i * 4, i + 1)
m.w(CFG + 64, CFGE | 1 << 8 | 8)
check("wrapped mode: none from software", m.r(KEYVALID), 0)
m.end()

# A machine with a secure world: qtest's accesses are non-secure
m = Machine("secure=on,virtualization=on,ufs=on,subsys=off")
set_wrapping_key(m, PBK, IV)
check("secure machine: the normal world cannot set a wrapping key", m.r(KW + 0x30), 0)
log = m.end()
check("  refused, without the value in the log",
      ("non-secure write to the wrapping key" in log,
       bool(re.search("0x0?%x" % words(PBK)[0], log))), (True, False))

m = Machine("secure=off,ufs=off,subsys=off")
set_wrapping_key(m, PBK, IV)
check("no UFS block: VALID stays 0", m.r(KW + 0x30), 0)
check("  and the log is silent", "msoc-ufs" in m.end(), False)
print("RESULT", "FAIL" if bad else "PASS")
sys.exit(bad != 0)
