#!/usr/bin/env python3
"""
Hardware-wrapped keys on a running msoc device: the kernel's ioctls, fmp_kw.ko, the FMP trusted
app and FMP together, against a second implementation on the host (fmp_kw.py).

Usage: python3 tests/fmp/fmp_kw_device_test.py [--serial S] [--state FILE]
  --state FILE   keep this boot's wrapped keys in FILE; if FILE is there, from an earlier boot of
                 the same device, first test them: the storage form is still good, the boot form
                 is refused
Needs root (userdebug image) and the disks on UFS. The sdcard is unmounted meanwhile, and
256 KiB in its middle are overwritten.
"""
import argparse
import glob
import hashlib
import hmac
import json
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fmp_kw
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

ROOT = os.path.realpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../.."))
OUT = ROOT + "/build/fmp_test"
DIR = "/data/fmp_kw_test"
BLOCK = 200000                  # of the sdcard
BLOCKS = 64
EINVAL, EBADMSG = 22, 74
FMP_REFUSES = EINVAL            # what the UFS driver makes of it, and the reader gets

ap = argparse.ArgumentParser()
ap.add_argument("--serial", default="127.0.0.1:6620")
ap.add_argument("--state")
args = ap.parse_args()
ADB = [ROOT + "/cf/arm64/bin/adb", "-s", args.serial]
failed = 0


def adb(*a):
    return subprocess.run(ADB + list(a), stdin=subprocess.DEVNULL, capture_output=True,
                          text=True).stdout


def tool(*a):
    """(errno, bytes) of one command of fmp_kw_test"""
    out = adb("shell", "su", "0", "/data/local/tmp/fmp_kw_test",
              *[x.hex() if isinstance(x, bytes) else str(x) for x in a]).split()
    if out[:1] == ["ok"]:
        return 0, bytes.fromhex(out[1]) if len(out) > 1 else b""
    if out[:1] == ["error"]:
        return int(out[1]), b""
    sys.exit(f"{a[0]}: unexpected answer {out}")


def check(name, ok, more=""):
    global failed
    failed += not ok
    print(("PASS  " if ok else "FAIL  ") + name + (f" ({more})" if more != "" else ""), flush=True)


def flip(blob, at):
    return blob[:at] + bytes([blob[at] ^ 1]) + blob[at + 1:]


def identifier(class_key):
    """fscrypt's name of a wrapped key: HKDF-SHA512 of the software secret, context 8"""
    prk = hmac.new(bytes(64), fmp_kw.derive(class_key)[1], hashlib.sha512).digest()
    return hmac.new(prk, b"fscrypt\0\x08\x01", hashlib.sha512).digest()[:16]


def good(name, key, eph, block):
    """a boot-wrapped key of the class key @key in both uses"""
    e, ident = tool("addkey", "/data", eph)
    check(f"{name}: identifier in fscrypt as computed here", ident == identifier(key),
          ident.hex() or e)
    e, _ = tool("encfile", DIR, ident)
    check(f"{name}: file on F2FS, read from the disk", e == 0, e or "")
    tool("rmkey", "/data", ident)
    for c in "dmwrite", "dmread":
        e, _ = tool(c, CARD, eph, block)
        check(f"{name}: {c} through dm-default-key", e == 0, e or "")


def bad(name, eph, disk_accepts=False):
    e, _ = tool("addkey", "/data", eph)
    check(f"{name}: refused by the app", e == EBADMSG, e)
    # reads what good() wrote: with a key FMP accepts, that is readable
    e, _ = tool("dmread", CARD, eph, BLOCK)
    check(f"{name}: " + ("accepted by FMP, same key" if disk_accepts else "refused by FMP"),
          e == (0 if disk_accepts else FMP_REFUSES), e)


def on_disk():
    """the 256 KiB of the sdcard as the disk image has them"""
    inst = max(glob.glob("/var/tmp/cvd/*/*/home/cuttlefish/instances/cvd-1"), key=os.path.getmtime)
    raw = OUT + "/card.raw"
    subprocess.run([ROOT + "/build/qemu/qemu-img", "dd", "-U", "-f", "qcow2", "-O", "raw", "bs=4096",
                    f"skip={BLOCK}", f"count={BLOCK + BLOCKS}", f"if={inst}/sdcard_overlay.img",
                    "of=" + raw], check=True, capture_output=True)
    with open(raw, "rb") as f:
        return f.read(BLOCKS * 4096)


os.makedirs(OUT, exist_ok=True)
subprocess.run(["aarch64-linux-gnu-gcc", "-static", "-O2", "-Wall", "-o", OUT + "/fmp_kw_test",
                ROOT + "/tests/fmp/fmp_kw_test.c"], check=True)
adb("push", OUT + "/fmp_kw_test", "/data/local/tmp/")
adb("shell", "chmod 755 /data/local/tmp/fmp_kw_test")
# by unit number: the disks register in parallel, and sda, sdb... are in the order they came
unit = {}
for w in adb("shell", "su 0 ls -d /sys/class/scsi_disk/0:0:0:*/device/block/*").split():
    unit[int(w.split("/")[4].split(":")[3])] = "/dev/block/" + os.path.basename(w)
DISK, CARD = unit[0], unit[2]   # the key ioctls work on any disk of the UFS device
card = [w for w in adb("shell", "su 0 sm list-volumes public").split() if w.startswith("public:")]
if card:
    adb("shell", "su 0 sm unmount " + card[0])

KEY = bytes(range(0x40, 0x60))
boot = adb("shell", "cat /proc/sys/kernel/random/boot_id").strip()
state = json.load(open(args.state)) if args.state and os.path.exists(args.state) else None
if state and state["boot"] != boot:
    e, eph = tool("prepare", DISK, bytes.fromhex(state["lt"]))
    check("storage-wrapped key of an earlier boot: accepted", e == 0 and len(eph) == 128, e)
    if e == 0:
        good("earlier boot's key", KEY, eph, BLOCK)
        check("  wrapped differently in this boot", eph.hex() != state["eph"])
    bad("boot-wrapped key of an earlier boot", bytes.fromhex(state["eph"]))

e, lt = tool("import", DISK, KEY)
check("import", e == 0 and len(lt) == 64, e or f"{len(lt)} bytes")
e, lt2 = tool("import", DISK, KEY)
check("the same key imported again: another nonce", e == 0 and lt2 != lt)
e, eph = tool("prepare", DISK, lt)
check("prepare", e == 0 and len(eph) == 128, e or f"{len(eph)} bytes")
good("imported key", KEY, eph, BLOCK)

inline, _ = fmp_kw.derive(KEY)
data, got = on_disk(), b""
for i in range(BLOCKS):
    dec = Cipher(algorithms.AES(inline),
                 modes.XTS((BLOCK + i).to_bytes(16, "little"))).decryptor()
    got += dec.update(data[i * 4096:(i + 1) * 4096])
want = bytes((i // 4096 * 31 + i * 7 + (i >> 8)) & 0xff for i in range(BLOCKS * 4096))
check("disk image decrypted here with the derived key", got == want)

e, lt_g = tool("generate", DISK)
check("generate", e == 0 and len(lt_g) == 64, e or f"{len(lt_g)} bytes")
e, eph_g = tool("prepare", DISK, lt_g)
e, ident = tool("addkey", "/data", eph_g)
check("generated key in fscrypt", e == 0 and len(ident) == 16, e or "")
if e == 0:
    tool("rmkey", "/data", ident)

for name, at in ("version", 0), ("nonce", 5), ("key", 20), ("tag", 63):
    e, _ = tool("prepare", DISK, flip(lt, at))
    check(f"storage-wrapped key with a changed {name}: refused", e == EBADMSG, e)
e, _ = tool("prepare", DISK, lt[:-1])
check("storage-wrapped key one byte short: refused", e == EBADMSG, e)
for n in 31, 64:
    e, _ = tool("import", DISK, bytes(n))
    check(f"import of a key of {n} bytes: EINVAL", e == EINVAL, e)
bad("changed encryption key", flip(eph, 3))
bad("changed tag of the encryption key", flip(eph, 70))
bad("changed software secret", flip(eph, 90), disk_accepts=True)
bad("secret of another key", eph[:80] + eph_g[80:], disk_accepts=True)
e, _ = tool("dmread", CARD, eph, BLOCK)
check("the key itself still works", e == 0, e or "")

if card:
    adb("shell", "su 0 sm mount " + card[0])
adb("shell", "rm /data/local/tmp/fmp_kw_test")
if args.state:
    json.dump({"boot": boot, "lt": lt.hex(), "eph": eph.hex()}, open(args.state, "w"))
print("RESULT", "FAIL" if failed else "PASS")
sys.exit(failed > 0)
