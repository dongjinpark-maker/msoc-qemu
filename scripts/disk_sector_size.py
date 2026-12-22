#!/usr/bin/env python3
"""Give the disks of a Cuttlefish device the partition tables of another sector size.

Cuttlefish makes its disks for virtio-blk, with sectors of 512 bytes. A UFS logical unit has
blocks of 4096 bytes, and partition tables count in sectors: the same disk needs another table.
The partitions themselves stay where they are; all of them start and end at multiples of 4096.

  disk_sector_size.py --sector 4096|512 [--qemu-dir <directory>] [--sdcard <image>[:<overlay>]]
                      [<image>[:<overlay>]...]

  <image>     a raw disk image with a GPT: both copies of the GPT are rewritten in place. If
              it is a qcow2 overlay itself, its backing file is the image
  <overlay>   the qcow2 overlay QEMU uses on top of it. The guest does not write the GPT, but it
              writes the first partition, and with it the overlay gets a copy of the old table
              (qcow2 copies 64 KiB at once): the table is written there as well then
  --sdcard    an image with an MBR and one FAT partition. The MBR is rewritten. A FAT with
              512-byte sectors cannot be used on a UFS unit: for 4096 the partition is formatted
              again and the overlay made anew, WHICH EMPTIES THE CARD. (A FAT with 4096-byte
              sectors works on both kinds of disk.)

The time stamps of the images are kept: Cuttlefish compares them with those of the overlays to
decide whether an overlay is out of date. Nothing is written when the tables are right already.
Not for disks that are in use. The programs qemu-img and qemu-io are looked for in --qemu-dir.
"""
import argparse
import json
import os
import struct
import subprocess
import sys
import tempfile
import zlib

HDR = "<8sIIIIQQQQ16sQIII"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HEAD = 24576        # both layouts of the first copy end before this (the first partition may
                    # begin earlier: only the parts of the table are written)


class Gpt:
    """One GPT, read from the first copy of a table with sectors of any size."""

    def __init__(self, head, sector, size):
        h = struct.unpack_from(HDR, head, sector)
        self.sector, self.size, self.mbr = sector, size, head[:512]
        self.guid, elba, n, es = h[9], h[10], h[11], h[12]
        raw = bytearray(head[sector:sector + h[2]])
        raw[16:20] = bytes(4)
        ents = head[elba * sector:elba * sector + n * es]
        if h[0] != b"EFI PART" or es != 128 or zlib.crc32(raw) != h[3] or zlib.crc32(ents) != h[13]:
            raise ValueError("no valid GPT")
        self.parts = []         # (type and unique GUID, start, end in bytes, attributes and name)
        for i in range(n):
            e = ents[i * 128:(i + 1) * 128]
            a, b = struct.unpack_from("<QQ", e, 32)
            self.parts.append((e[:32], a * sector, (b + 1) * sector, e[48:]) if any(e[:16]) else None)
        while self.parts and not self.parts[-1]:
            self.parts.pop()

    def pieces(self, sector):
        """The table for this sector size: a list of (offset, bytes)."""
        used = [p for p in self.parts if p]
        first = min(p[1] for p in used)
        last = max(p[2] for p in used)
        entries = min(128, (first - 2 * sector) // 128)
        table = b""
        for p in self.parts:
            if p and (p[1] % sector or p[2] % sector):
                raise ValueError("a partition is not aligned to %d bytes" % sector)
            table += (p[0] + struct.pack("<QQ", p[1] // sector, p[2] // sector - 1) + p[3]
                      if p else bytes(128))
        if len(self.parts) > entries or self.size % sector:
            raise ValueError("no room for the table")
        table = table.ljust(entries * 128, b"\0")
        nsec = self.size // sector
        tsec = -(-len(table) // sector)
        if (nsec - 1 - tsec) * sector < last:
            raise ValueError("no room for the second copy")

        def header(my, other, elba):
            x = struct.pack(HDR, b"EFI PART", 0x10000, 92, 0, 0, my, other, first // sector,
                            nsec - 2 - tsec, self.guid, elba, entries, 128, zlib.crc32(table))
            return x[:16] + struct.pack("<I", zlib.crc32(x)) + x[20:]

        mbr = bytearray(self.mbr)       # one partition over the whole disk
        struct.pack_into("<I", mbr, 458, min(nsec - 1, 0xFFFFFFFF))
        return [(0, bytes(mbr)), (sector, header(1, nsec - 1, 2)), (2 * sector, table),
                ((nsec - 1 - tsec) * sector, table), ((nsec - 1) * sector, header(nsec - 1, 1, nsec - 1 - tsec))]


def read_overlay(tools, overlay, offset, length):
    """What the guest sees at this place of the disk. Offset and length: multiples of 512."""
    with tempfile.NamedTemporaryFile() as t:
        subprocess.run([tools + "/qemu-img", "dd", "-O", "raw", "bs=512", "skip=%d" % (offset // 512),
                        "count=%d" % ((offset + length) // 512), "if=" + overlay, "of=" + t.name],
                       check=True, stdout=subprocess.DEVNULL)
        return t.read()[:length]


def write_overlay(tools, overlay, pieces):
    with tempfile.TemporaryDirectory() as d:
        args = []
        for i, (offset, data) in enumerate(pieces):
            name = "%s/%d" % (d, i)
            with open(name, "wb") as f:
                f.write(data.ljust(-(-len(data) // 512) * 512, b"\0"))
            args += ["-c", "write -s %s %d %d" % (name, offset, os.path.getsize(name))]
        subprocess.run([tools + "/qemu-io", "-f", "qcow2"] + args + [overlay], check=True,
                       stdout=subprocess.DEVNULL)


def write_image(image, pieces):
    st = os.stat(image)
    with open(image, "r+b") as f:
        for offset, data in pieces:
            f.seek(offset)
            f.write(data)
        f.flush()
        os.fsync(f.fileno())
    os.utime(image, ns=(st.st_atime_ns, st.st_mtime_ns))


def differs(read, pieces):
    return any(read(o, -(-len(d) // 512) * 512)[:len(d)] != d for o, d in pieces)


def raw_reader(image):
    def read(offset, length):
        with open(image, "rb") as f:
            f.seek(offset)
            return f.read(length)
    return read


def update(image, overlay, pieces, tools):
    changed = []
    if differs(raw_reader(image), pieces):
        write_image(image, pieces)
        changed.append("image")
    if overlay and os.path.exists(overlay) and \
            differs(lambda o, n: read_overlay(tools, overlay, o, n), pieces):
        write_overlay(tools, overlay, pieces)
        changed.append("overlay")
    return changed


def image_and_overlay(arg, tools):
    """'<image>', '<image>:<overlay>' or '<overlay>' of the command line. Absolute paths:
    newfs_msdos takes a name without a directory for one in /dev."""
    image, _, overlay = arg.partition(":")
    if not overlay and raw_reader(image)(0, 4) == b"QFI\xfb":
        overlay = image
        info = subprocess.run([tools + "/qemu-img", "info", "--output=json", overlay], check=True,
                              stdout=subprocess.PIPE).stdout
        image = json.loads(info)["full-backing-filename"]
    return os.path.abspath(image), overlay and os.path.abspath(overlay)


def convert_gpt(image, overlay, sector, tools):
    size = os.path.getsize(image)
    head = raw_reader(image)(0, HEAD)
    gpt = None
    for s in (512, 4096):
        try:
            gpt = Gpt(head, s, size)
            break
        except (ValueError, struct.error):
            pass
    if not gpt:
        sys.exit("%s: no GPT" % image)
    changed = update(image, overlay, gpt.pieces(sector), tools)
    print("%s: %d partitions, %d-byte sectors%s" % (
        os.path.basename(image), sum(1 for p in gpt.parts if p), sector,
        ": rewritten in " + " and ".join(changed) if changed else ""))


def convert_sdcard(image, overlay, sector, tools, newfs):
    read = raw_reader(image)
    mbr = bytearray(read(0, 512))
    size = os.path.getsize(image)
    if mbr[510:] != b"\x55\xaa" or not mbr[450]:
        sys.exit("%s: no MBR with a partition" % image)
    # the partition Cuttlefish makes begins at 1 MiB; its place tells the sector size
    start = 1 << 20
    if struct.unpack_from("<I", mbr, 454)[0] not in (start // 512, start // 4096):
        sys.exit("%s: unknown partition layout" % image)
    length = (size - start) // 4096 * 4096
    struct.pack_into("<II", mbr, 454, start // sector, length // sector)
    formatted = ""
    if sector == 4096 and struct.unpack_from("<H", read(start, 512), 11)[0] != 4096:
        st = os.stat(image)
        subprocess.run([newfs, "-F", "32", "-m", "0xf8", "-o", "0", "-c", "1", "-h", "255", "-u", "63",
                        "-S", "4096", "-s", str(length // 4096), "-@", str(start), image],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        os.utime(image, ns=(st.st_atime_ns, st.st_mtime_ns))
        if overlay:
            subprocess.run([tools + "/qemu-img", "create", "-q", "-f", "qcow2", "-b", image, "-F",
                            "raw", overlay], check=True)
        formatted = ", formatted"
    changed = update(image, overlay, [(0, bytes(mbr))], tools)
    print("%s: sdcard, %d-byte sectors%s%s" % (
        os.path.basename(image), sector, formatted,
        ": rewritten in " + " and ".join(changed) if changed else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sector", type=int, choices=(512, 4096), required=True)
    ap.add_argument("--qemu-dir", default=ROOT + "/build/qemu")
    ap.add_argument("--newfs", default=ROOT + "/cf/arm64/bin/newfs_msdos")
    ap.add_argument("--sdcard", default="")
    ap.add_argument("disks", nargs="*")
    a = ap.parse_args()
    for d in a.disks:
        convert_gpt(*image_and_overlay(d, a.qemu_dir), a.sector, a.qemu_dir)
    if a.sdcard:
        convert_sdcard(*image_and_overlay(a.sdcard, a.qemu_dir), a.sector, a.qemu_dir, a.newfs)


main()
