#!/usr/bin/env python3
"""Signing and boot storage tool for the msoc boot chain (S3f).

  msoc_image.py keygen --key root0.pem [--alg ecdsa-p384|rsa4096]
  msoc_image.py pubkey --key root0.pem --header msoc_root_pubkey.h
  msoc_image.py sign   --key root0.pem --in bl2.bin --out bl2.slot --slot bl2
                       [--rb-count N] [--sign-type N] [--key-type N] [--key-index N]
  msoc_image.py verify --key root0.pem --in bl2.slot
  msoc_image.py boot0  --out boot0.img bl2=bl2.slot bootloader=lk.slot el3_mon=bl31.slot
  msoc_image.py layout

A signed slot is  [image][zero padding][rp_count sign_type key_type key_index][signature]:
four little-endian 32-bit words and 512 bytes of signature at the end of the slot, the
layout the public Exynos850 bootloader declares as SB_V40_SIGN_FIELD. The four words are the
parameters of the Exynos signing tool (cslv): rollback count, sign type, key type, key
index. The signature covers everything in front of it.

The key decides the algorithm, and with it the sign type written into the field:
  3  ECDSA P-384 over SHA-384 (default). The signature is r and s, 48 bytes each, big
     endian, at the start of the 512 bytes; the rest is zero.
  1  RSASSA-PKCS1-v1_5 with RSA-4096 over SHA-512. The signature fills the 512 bytes.
The numeric values of sign type and key type are this project's
(tfa/plat/msoc/include/msoc_secure_boot.h).

Slot offsets and sizes come from tfa/plat/msoc/include/msoc_boot0.h.
Key generation and signing use the openssl command line tool.
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LAYOUT_H = os.path.join(ROOT, "tfa/plat/msoc/include/msoc_boot0.h")

SIGN_LEN = 512
SIGN_FIELD_LEN = 16 + SIGN_LEN
SIGN_TYPE_RSA4096_SHA512 = 1
SIGN_TYPE_ECDSA384_SHA384 = 3
KEY_TYPE_ROOT = 0
RSA_BITS = 4096
P384_LEN = 48
ALGS = {  # name -> (sign type, name for the boot log)
    "ecdsa-p384": (SIGN_TYPE_ECDSA384_SHA384, "ECDSA P-384"),
    "rsa4096": (SIGN_TYPE_RSA4096_SHA512, "RSA-4096"),
}
# DER prefix of DigestInfo for SHA-512 (RFC 8017, section 9.2)
SHA512_DIGEST_INFO = bytes.fromhex("3051300d060960864801650304020305000440")


def layout():
    """{slot name: (byte offset, byte size)} and the size of the boot storage."""
    text = open(LAYOUT_H).read()

    def value(name):
        m = re.search(r"^#define\s+%s\s+(0x[0-9a-fA-F]+|\d+)" % name, text, re.M)
        if not m:
            sys.exit("%s: %s not found" % (LAYOUT_H, name))
        return int(m.group(1), 0)

    block = value("MSOC_BOOT0_BLOCK_SIZE")
    slots = {}
    for name in re.findall(r"^#define\s+MSOC_SLOT_(\w+)_BLKS\s", text, re.M):
        slots[name.lower()] = (value("MSOC_SLOT_%s_BLK" % name) * block,
                               value("MSOC_SLOT_%s_BLKS" % name) * block)
    return slots, value("MSOC_BOOT0_SIZE")


def openssl(*args, data=None):
    return subprocess.run(["openssl", *args], input=data, check=True, capture_output=True).stdout


def key_alg(key):
    """Algorithm of a private key file: a name of ALGS."""
    text = openssl("pkey", "-in", key, "-noout", "-text").decode()
    if "secp384r1" in text:
        return "ecdsa-p384"
    if re.search(r"Private-Key: \(%d bit" % RSA_BITS, text):
        return "rsa4096"
    sys.exit("%s: neither an ECDSA P-384 nor an RSA-%d key" % (key, RSA_BITS))


def modulus(key):
    out = openssl("rsa", "-in", key, "-noout", "-modulus").decode()
    return int(out.strip().split("=", 1)[1], 16)


def p384_point(key):
    """Public point of an EC key, uncompressed: 0x04 | X | Y."""
    der = openssl("pkey", "-in", key, "-pubout", "-outform", "DER")
    point = der[-(1 + 2 * P384_LEN):]
    if point[0] != 4:
        sys.exit("%s: unexpected public key encoding" % key)
    return point


def der_to_raw(der):
    """ECDSA signature: DER SEQUENCE { INTEGER r, INTEGER s } -> r | s, fixed width."""
    def integer(buf, pos):
        if buf[pos] != 0x02 or buf[pos + 1] >= 0x80:
            sys.exit("unexpected ECDSA signature encoding")
        n = buf[pos + 1]
        return int.from_bytes(buf[pos + 2:pos + 2 + n], "big"), pos + 2 + n
    if der[0] != 0x30 or der[1] >= 0x80 or der[1] != len(der) - 2:
        sys.exit("unexpected ECDSA signature encoding")
    r, pos = integer(der, 2)
    s_, pos = integer(der, pos)
    if pos != len(der):
        sys.exit("unexpected ECDSA signature encoding")
    return r.to_bytes(P384_LEN, "big") + s_.to_bytes(P384_LEN, "big")


def raw_to_der(raw):
    def integer(b):
        b = b.lstrip(b"\x00") or b"\x00"
        if b[0] & 0x80:
            b = b"\x00" + b
        return bytes([0x02, len(b)]) + b
    body = integer(raw[:P384_LEN]) + integer(raw[P384_LEN:2 * P384_LEN])
    return bytes([0x30, len(body)]) + body


def cmd_keygen(a):
    if os.path.exists(a.key):
        print("%s exists, kept (%s)" % (a.key, key_alg(a.key)))
        return
    os.makedirs(os.path.dirname(os.path.abspath(a.key)), exist_ok=True)
    if a.alg == "ecdsa-p384":
        openssl("genpkey", "-algorithm", "EC", "-pkeyopt", "ec_paramgen_curve:secp384r1",
                "-pkeyopt", "ec_param_enc:named_curve", "-out", a.key)
    else:
        # public exponent 65537: the verifier in the boot chain (libavb) supports only that
        openssl("genrsa", "-out", a.key, str(RSA_BITS))
    os.chmod(a.key, 0o600)
    print("generated %s (%s)" % (a.key, a.alg))


def cmd_pubkey(a):
    """Root public key as a C header, in the format of the boot chain's crypto backend."""
    alg = key_alg(a.key)
    if alg == "ecdsa-p384":
        blob = p384_point(a.key)
        what = "ECDSA P-384 point, uncompressed (0x04 | X | Y)"
    else:
        # libavb's format: bits, n0inv, n, rr (all big-endian)
        n = modulus(a.key)
        n0inv = (-pow(n, -1, 1 << 32)) % (1 << 32)
        rr = pow(2, 2 * RSA_BITS, n)
        blob = (struct.pack(">II", RSA_BITS, n0inv) + n.to_bytes(RSA_BITS // 8, "big") +
                rr.to_bytes(RSA_BITS // 8, "big"))
        what = "RSA-4096, libavb format"
    lines = ["/* Generated by scripts/msoc_image.py pubkey. Root public key: %s. */" % what,
             "/* sha256 of the key blob: %s */" % hashlib.sha256(blob).hexdigest(),
             "#define MSOC_ROOT_SIGN_TYPE\t%dU" % ALGS[alg][0],
             "#define MSOC_ROOT_SIGN_NAME\t\"%s\"" % ALGS[alg][1],
             "/* aligned: libavb reads an RSA key as 32-bit words, with alignment checks on */",
             "static const unsigned char msoc_root_pubkey[%d] __attribute__((aligned(8))) = {"
             % len(blob)]
    for i in range(0, len(blob), 12):
        lines.append("\t" + " ".join("0x%02x," % b for b in blob[i:i + 12]))
    lines.append("};")
    text = "\n".join(lines) + "\n"
    if os.path.exists(a.header) and open(a.header).read() == text:
        return                      # unchanged: keep the timestamp for make
    os.makedirs(os.path.dirname(os.path.abspath(a.header)), exist_ok=True)
    open(a.header, "w").write(text)
    print("wrote %s (%s)" % (a.header, alg))


def slot_size(a):
    if a.size:
        return a.size
    slots, _ = layout()
    if a.slot not in slots:
        sys.exit("unknown slot '%s' (known: %s)" % (a.slot, ", ".join(sorted(slots))))
    return slots[a.slot][1]


def cmd_sign(a):
    size = slot_size(a)
    image = open(a.infile, "rb").read()
    room = size - SIGN_FIELD_LEN
    if len(image) > room:
        sys.exit("%s: %d bytes do not fit the slot (%d bytes for the image)" %
                 (a.infile, len(image), room))
    alg = key_alg(a.key)
    # --sign-type only changes the number in the field (for tests); the key signs as it is
    sign_type = ALGS[alg][0] if a.sign_type is None else a.sign_type
    signed = image + bytes(room - len(image)) + struct.pack(
        "<IIII", a.rb_count, sign_type, a.key_type, a.key_index)
    if alg == "ecdsa-p384":
        sig = der_to_raw(openssl("dgst", "-sha384", "-sign", a.key, data=signed))
        sig += bytes(SIGN_LEN - len(sig))
    else:
        sig = openssl("dgst", "-sha512", "-sign", a.key, data=signed)
    if len(sig) != SIGN_LEN:
        sys.exit("signature is %d bytes, expected %d" % (len(sig), SIGN_LEN))
    open(a.out, "wb").write(signed + sig)
    print("signed %s -> %s (%s, %d bytes image, %d bytes slot, rb_count %d, key %d/%d)" %
          (a.infile, a.out, alg, len(image), size, a.rb_count, a.key_type, a.key_index))


def cmd_verify(a):
    slot = open(a.infile, "rb").read()
    signed, sig = slot[:-SIGN_LEN], slot[-SIGN_LEN:]
    rb_count, sign_type, key_type, key_index = struct.unpack("<IIII", signed[-16:])
    alg = key_alg(a.key)
    if alg == "ecdsa-p384":
        with tempfile.TemporaryDirectory() as d:
            pub, der = os.path.join(d, "pub.pem"), os.path.join(d, "sig.der")
            openssl("pkey", "-in", a.key, "-pubout", "-out", pub)
            open(der, "wb").write(raw_to_der(sig))
            good = subprocess.run(["openssl", "dgst", "-sha384", "-verify", pub,
                                   "-signature", der], input=signed,
                                  capture_output=True).returncode == 0
        ok = good and not any(sig[2 * P384_LEN:])
    else:
        n = modulus(a.key)
        em = pow(int.from_bytes(sig, "big"), 65537, n).to_bytes(SIGN_LEN, "big")
        digest = hashlib.sha512(signed).digest()
        want = (b"\x00\x01" + b"\xff" * (SIGN_LEN - 3 - len(SHA512_DIGEST_INFO) - len(digest))
                + b"\x00" + SHA512_DIGEST_INFO + digest)
        ok = em == want
    ok = ok and sign_type == ALGS[alg][0]
    print("%s: %s (%s, rb_count %d, sign type %d, key %d/%d)" %
          (a.infile, "signature OK" if ok else "signature BAD", alg, rb_count, sign_type,
           key_type, key_index))
    sys.exit(0 if ok else 1)


def cmd_boot0(a):
    slots, total = layout()
    img = bytearray(b"\xff" * total)        # erased flash
    for item in a.slots:
        name, path = item.split("=", 1)
        if name not in slots:
            sys.exit("unknown slot '%s' (known: %s)" % (name, ", ".join(sorted(slots))))
        off, size = slots[name]
        data = open(path, "rb").read()
        if len(data) != size:
            sys.exit("%s: %d bytes, slot '%s' is %d bytes (sign it with --slot %s)" %
                     (path, len(data), name, size, name))
        img[off:off + size] = data
        print("  %-10s offset 0x%07x (block 0x%04x)  %d bytes" % (name, off, off // 512, size))
    tmp = a.out + ".new"
    open(tmp, "wb").write(img)
    os.replace(tmp, a.out)          # a running device reads this file at every reboot
    print("wrote %s (%d bytes)" % (a.out, total))


def cmd_layout(a):
    slots, total = layout()
    print("boot storage: %d bytes" % total)
    for name, (off, size) in sorted(slots.items(), key=lambda kv: kv[1][0]):
        print("  %-10s block 0x%04x  offset 0x%07x  size 0x%06x (%d KiB)" %
              (name, off // 512, off, size, size // 1024))


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="cmd", required=True)

    s = sub.add_parser("keygen", help="generate a root key unless it exists")
    s.add_argument("--key", required=True)
    s.add_argument("--alg", choices=sorted(ALGS), default="ecdsa-p384")
    s.set_defaults(func=cmd_keygen)

    s = sub.add_parser("pubkey", help="write the public key as a C header for the boot ROM")
    s.add_argument("--key", required=True)
    s.add_argument("--header", required=True)
    s.set_defaults(func=cmd_pubkey)

    s = sub.add_parser("sign", help="pad an image to its slot and append the sign field")
    s.add_argument("--key", required=True)
    s.add_argument("--in", dest="infile", required=True)
    s.add_argument("--out", required=True)
    g = s.add_mutually_exclusive_group(required=True)
    g.add_argument("--slot", help="slot name of the boot storage layout")
    g.add_argument("--size", type=lambda v: int(v, 0), help="slot size in bytes")
    s.add_argument("--rb-count", type=lambda v: int(v, 0), default=0,
                   help="rollback protection count (default 0)")
    s.add_argument("--sign-type", type=int, default=None,
                   help="number written into the field (default: the key's sign type)")
    s.add_argument("--key-type", type=int, default=KEY_TYPE_ROOT)
    s.add_argument("--key-index", type=int, default=0)
    s.set_defaults(func=cmd_sign)

    s = sub.add_parser("verify", help="check a signed slot on the host")
    s.add_argument("--key", required=True)
    s.add_argument("--in", dest="infile", required=True)
    s.set_defaults(func=cmd_verify)

    s = sub.add_parser("boot0", help="assemble the boot storage image from signed slots")
    s.add_argument("--out", required=True)
    s.add_argument("slots", nargs="+", metavar="NAME=FILE")
    s.set_defaults(func=cmd_boot0)

    s = sub.add_parser("layout", help="print the slot table")
    s.set_defaults(func=cmd_layout)

    a = p.parse_args()
    a.func(a)


if __name__ == "__main__":
    main()
