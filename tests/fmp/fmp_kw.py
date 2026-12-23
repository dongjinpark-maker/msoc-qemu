#!/usr/bin/env python3
"""
The key formats of the FMP TA (trusty/app/fmp), a second implementation for tests on the host.

  derive()       inline encryption key and software secret of a class key: SP 800-108 counter
                 mode with AES-256-CMAC, labels and contexts of the variant "kdf1" of Android's
                 vts_kernel_encryption_test
  seal(), open() AES-256-GCM-SIV (RFC 8452)
  eph_blob()     what the kernel gets: inline key and secret, wrapped for one boot

Run as a program it checks itself: the derivation against the values in the VTS source, the
AEAD against BoringSSL's test file (which holds the vectors of the RFC), if src/trusty is there.
"""
import os
import struct
import sys

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.cmac import CMAC

KDF_LABEL = bytes.fromhex("0000400000000000000020")
KDF_INLINE = b"inline encryption key" + bytes(3) + bytes.fromhex("000000024300825000000000")
KDF_SECRET = b"raw secret" + bytes(6) + bytes.fromhex("000000021700805000000000")


def _kdf(key, context, size):
    out = b""
    for i in range(1, size // 16 + 1):
        m = CMAC(algorithms.AES(key))
        m.update(struct.pack(">I", i) + KDF_LABEL + b"\0" + context + struct.pack(">I", size * 8))
        out += m.finalize()
    return out


def derive(class_key):
    """(inline encryption key: 64 bytes, software secret: 32 bytes)"""
    return _kdf(class_key, KDF_INLINE, 64), _kdf(class_key, KDF_SECRET, 32)


def _ecb(key, data):
    e = Cipher(algorithms.AES(key), modes.ECB()).encryptor()
    return e.update(data) + e.finalize()


def _dot(a, b):
    """a * b * x^-128 in the field of POLYVAL, bit 0 of byte 0 is x^0"""
    r = 0
    for i in range(128):
        if a >> i & 1:
            r ^= b
        # divide by x: x^128 + x^127 + x^126 + x^121 + 1
        r = (r ^ (1 << 128 | 1 << 127 | 1 << 126 | 1 << 121 | 1)) >> 1 if r & 1 else r >> 1
    return r


def _polyval(h, data):
    h, s = int.from_bytes(h, "little"), 0
    for i in range(0, len(data), 16):
        s = _dot(s ^ int.from_bytes(data[i:i + 16], "little"), h)
    return s.to_bytes(16, "little")


def _pad(b):
    return b + bytes(-len(b) % 16)


def _keys(key, nonce):
    b = [_ecb(key, struct.pack("<I", i) + nonce)[:8] for i in range(2 + len(key) // 8)]
    return b[0] + b[1], b"".join(b[2:])


def _tag(auth, enc, nonce, plain, aad):
    s = _polyval(auth, _pad(aad) + _pad(plain) + struct.pack("<QQ", len(aad) * 8, len(plain) * 8))
    s = bytearray(x ^ y for x, y in zip(s, nonce + bytes(4)))
    s[15] &= 0x7f
    return _ecb(enc, bytes(s))


def _ctr(enc, tag, data):
    start, rest = struct.unpack("<I", tag[:4])[0], tag[4:15] + bytes([tag[15] | 0x80])
    n = (len(data) + 15) // 16
    ks = _ecb(enc, b"".join(struct.pack("<I", start + i & 0xffffffff) + rest for i in range(n)))
    return bytes(x ^ y for x, y in zip(data, ks))


def seal(key, nonce, plain, aad=b""):
    auth, enc = _keys(key, nonce)
    tag = _tag(auth, enc, nonce, plain, aad)
    return _ctr(enc, tag, plain) + tag if plain else tag


def open_(key, nonce, sealed, aad=b""):
    """the plaintext, or None"""
    auth, enc = _keys(key, nonce)
    data, tag = sealed[:-16], sealed[-16:]
    plain = _ctr(enc, tag, data) if data else b""
    return plain if _tag(auth, enc, nonce, plain, aad) == tag else None


def eph_blob(class_key, pbk, iv, secret_key):
    inline, secret = derive(class_key)
    first = seal(pbk, iv, inline)
    return first + seal(secret_key, iv, secret, first)


def _selftest():
    inline, secret = derive(bytes(32))
    assert inline[:8].hex() == "cbe5db40215a3d38"
    assert secret.hex() == "e26fb19b4fb6266fc7c5fc9654efad643cfebc64c097341155195595c28d5ec9"
    print("PASS  derivation: values of the VTS source")
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                     "../../src/trusty/external/boringssl/src/crypto/cipher/test/"
                     "aes_256_gcm_siv_tests.txt")
    if not os.path.exists(f):
        print("SKIP  AES-256-GCM-SIV: no", os.path.relpath(f))
        return
    n, v = 0, {}
    for line in list(open(f)) + ["\n"]:
        line = line.strip()
        if ":" in line and not line.startswith("#"):
            k, x = line.split(":", 1)
            v[k.strip()] = bytes.fromhex(x.strip().strip('"'))
        elif not line and "KEY" in v:
            want = v["CT"] + v["TAG"]
            assert seal(v["KEY"], v["NONCE"], v["IN"], v["AD"]) == want, v
            assert open_(v["KEY"], v["NONCE"], want, v["AD"]) == v["IN"]
            assert open_(v["KEY"], v["NONCE"], want[:-1] + bytes([want[-1] ^ 1]), v["AD"]) is None
            n, v = n + 1, {}
    assert n > 20
    print(f"PASS  AES-256-GCM-SIV: {n} vectors of BoringSSL's test file")


if __name__ == "__main__":
    sys.exit(_selftest())
