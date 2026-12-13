#!/usr/bin/env python3
"""Host tests of the boot chain's own crypto code (tfa/plat/msoc/msoc_sha384.c and, with
MSOC_SIGN_ALG=ecdsa-p384, the ECDSA P-384 verification the stages are built with).

Usage: scripts/fw_crypto_test.py [--backend fast|mbedtls] [--random N] [--wycheproof FILE]

The sources are compiled for the host with a small driver (tests/fw_crypto/driver.c) and
compared with other implementations:
  SHA-384   FIPS 180-4 examples, then random lengths and alignments against Python's hashlib
  ECDSA     signatures made by OpenSSL (python3-cryptography) over random messages with
            random keys must verify; the same with one bit changed in the message, r, s or
            the key must not; a list of malformed inputs (r or s zero, r or s >= n, a point
            that is not on the curve, wrong lengths) must be refused
  --wycheproof FILE   also run the cases of a Wycheproof file in P1363 form
                      (ecdsa_secp384r1_sha384_p1363_test.json)
Exit code 0 only if every case agrees.
"""
import argparse, hashlib, json, os, random, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # the repository
PLAT = ROOT + "/tfa/plat/msoc"
N = 0xffffffffffffffffffffffffffffffffffffffffffffffffc7634d81f4372ddf581a0db248b0a77aecec196accc52973
P = 2**384 - 2**128 - 2**96 + 2**32 - 1


def build(backend, key_header_dir, out):
    src = [ROOT + "/tests/fw_crypto/driver.c", PLAT + "/msoc_sha384.c"]
    inc = ["-I" + PLAT + "/include", "-I" + key_header_dir]
    defs = []
    if backend == "fast":
        src.append(PLAT + "/msoc_p384.c")
    elif backend == "mbedtls":
        mb = ROOT + "/src/mbedtls"
        src.append(PLAT + "/msoc_mbedtls_crypto.c")
        src += [mb + "/library/" + f for f in ("asn1parse.c", "asn1write.c", "bignum.c", "bignum_core.c",
                                               "constant_time.c", "ecdsa.c", "ecp.c", "ecp_curves.c",
                                               "memory_buffer_alloc.c", "platform.c", "platform_util.c")]
        inc += ["-I" + mb + "/include", "-I" + ROOT + "/tests/fw_crypto"]
        defs += ['-DMBEDTLS_CONFIG_FILE="host_mbedtls_config.h"']
    cmd = ["gcc", "-O2", "-g", "-Wall", "-Wextra", "-Wno-unused-parameter", "-o", out] + defs + inc + src
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.exit("host build failed:\n" + r.stderr[-3000:])
    if r.stderr.strip():
        print(r.stderr.strip())


class Driver:
    def __init__(self, exe):
        self.p = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def ask(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().strip()

    def sha(self, data, off=0):
        return self.ask("sha %d %s" % (off, data.hex() or "-"))

    def verify(self, key, sig, data):
        return self.ask("verify %s %s %s" % (key.hex() or "-", sig.hex() or "-", data.hex() or "-")) == "1"


def test_sha(d, rnd, count):
    bad = 0
    fips = [(b"abc", "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed"
                     "8086072ba1e7cc2358baeca134c825a7"),
            (b"", "38b060a751ac96384cd9327eb1b1e36a21fdb71114be07434c0cc7bf63f6e1da"
                  "274edebfe76f65fbd51ad2f14898b95b"),
            (b"abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqr"
             b"lmnopqrsmnopqrstnopqrstu",
             "09330c33f71147e83d192fc782cd1b4753111b173b3b05d22fa08086e3b0f712"
             "fcc7c71a557e2db966c3e9fa91746039")]
    for msg, want in fips:
        if d.sha(msg) != want:
            print("FAIL  sha384 FIPS example, %d bytes" % len(msg))
            bad += 1
    lengths = list(range(0, 300)) + [rnd.randrange(300, 200000) for _ in range(count)]
    for n in lengths:
        data = rnd.randbytes(n)
        off = rnd.randrange(0, 16)
        if d.sha(data, off) != hashlib.sha384(data).hexdigest():
            print("FAIL  sha384, %d bytes at offset %d" % (n, off))
            bad += 1
    print("%s  SHA-384: %d FIPS examples, %d lengths and alignments against hashlib" %
          ("PASS" if bad == 0 else "FAIL", len(fips), len(lengths)))
    return bad


def test_ecdsa(d, rnd, count):
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature

    def keypair():
        k = ec.generate_private_key(ec.SECP384R1())
        pub = k.public_key().public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
        return k, pub

    def sign(k, msg):
        r, s = decode_dss_signature(k.sign(msg, ec.ECDSA(hashes.SHA384())))
        return r, s

    def field(r, s, pad=0):
        return r.to_bytes(48, "big") + s.to_bytes(48, "big") + bytes(pad)

    def flip(b, bit):
        b = bytearray(b)
        b[bit // 8] ^= 1 << (bit % 8)
        return bytes(b)

    bad = good_n = neg_n = 0
    k, pub = keypair()
    for i in range(count):
        if i % 8 == 0:
            k, pub = keypair()
        msg = rnd.randbytes(rnd.randrange(0, 2000))
        r, s = sign(k, msg)
        sig = field(r, s, rnd.choice([0, 0, 416]))      # the sign field is 512 bytes, zero behind r and s
        good_n += 1
        if not d.verify(pub, sig, msg):
            print("FAIL  good signature refused (case %d)" % i)
            bad += 1
        # the other valid form of the same signature
        good_n += 1
        if not d.verify(pub, field(r, N - s), msg):
            print("FAIL  good signature with n - s refused (case %d)" % i)
            bad += 1
        negs = [("message bit", pub, sig, flip(msg, rnd.randrange(len(msg) * 8)) if msg else b"\x00"),
                ("r bit", pub, flip(sig, rnd.randrange(384)), msg),
                ("s bit", pub, flip(sig, 384 + rnd.randrange(384)), msg),
                ("key bit", flip(pub, 8 + rnd.randrange(768)), sig, msg),
                ("r and s swapped", pub, field(s, r), msg),
                ("signature of another message", pub, sig, msg + b"x")]
        for what, kk, ss, mm in negs:
            neg_n += 1
            if d.verify(kk, ss, mm):
                print("FAIL  accepted: %s (case %d)" % (what, i))
                bad += 1
    # malformed inputs
    k, pub = keypair()
    msg = b"malformed input tests"
    r, s = sign(k, msg)
    x = int.from_bytes(pub[1:49], "big")
    y = int.from_bytes(pub[49:], "big")
    mal = [("r = 0", pub, field(0, s)), ("s = 0", pub, field(r, 0)), ("r = s = 0", pub, field(0, 0)),
           ("r = n", pub, field(N, s)), ("s = n", pub, field(r, N)),
           ("r + n", pub, (r + N).to_bytes(48, "big") + s.to_bytes(48, "big")) if r + N < 2**384 else None,
           ("s + n", pub, r.to_bytes(48, "big") + (s + N).to_bytes(48, "big")) if s + N < 2**384 else None,
           ("r = 2^384 - 1", pub, field(2**384 - 1, s)), ("s = 2^384 - 1", pub, field(r, 2**384 - 1)),
           ("r = 1", pub, field(1, s)), ("s = 1", pub, field(r, 1)),
           ("r = n - 1", pub, field(N - 1, s)), ("s = n - 1", pub, field(r, N - 1)),
           ("non-zero byte behind r and s", pub, field(r, s) + bytes(100) + b"\x01"),
           ("signature too short", pub, field(r, s)[:95]),
           ("key without the 0x04", pub[1:], field(r, s)),
           ("key with 0x02 in front", b"\x02" + pub[1:], field(r, s)),
           ("key too long", pub + b"\x00", field(r, s)),
           ("empty key", b"", field(r, s)),
           ("key not on the curve", pub[:-1] + bytes([pub[-1] ^ 1]), field(r, s)),
           ("key (0, 0)", b"\x04" + bytes(96), field(r, s)),
           ("key x = p", b"\x04" + P.to_bytes(48, "big") + pub[49:], field(r, s)),
           ("key y = p", b"\x04" + pub[1:49] + P.to_bytes(48, "big"), field(r, s)),
           ("key x + p", b"\x04" + (x + P).to_bytes(48, "big") + pub[49:], field(r, s)) if x + P < 2**384 else None,
           ("key with -y", b"\x04" + pub[1:49] + (P - y).to_bytes(48, "big"), field(r, s))]
    for case in mal:
        if case is None:
            continue
        what, kk, ss = case
        neg_n += 1
        if d.verify(kk, ss, msg):
            print("FAIL  accepted: %s" % what)
            bad += 1
    if not d.verify(pub, field(r, s), msg):
        print("FAIL  the key of the malformed-input tests does not verify its own signature")
        bad += 1
    print("%s  ECDSA P-384: %d good signatures accepted, %d bad inputs refused" %
          ("PASS" if bad == 0 else "FAIL", good_n, neg_n))
    return bad


def test_wycheproof(d, path):
    """Wycheproof vectors, P1363 signatures (r | s, fixed width). The driver hashes the message itself."""
    data = json.load(open(path))
    bad = n = skipped = 0
    for group in data["testGroups"]:
        key = group.get("publicKey") or group.get("key")
        pub = bytes.fromhex(key["uncompressed"])
        for t in group["tests"]:
            sig = bytes.fromhex(t["sig"])
            msg = bytes.fromhex(t["msg"])
            want = t["result"]
            if len(sig) != 96:
                # other widths cannot be put into the sign field as they are: must be refused
                got = d.verify(pub, sig, msg)
                n += 1
                if got and want == "invalid":
                    print("FAIL  wycheproof tcId %d (%s): accepted, %d-byte signature" % (t["tcId"], t["comment"], len(sig)))
                    bad += 1
                continue
            got = d.verify(pub, sig, msg)
            n += 1
            if want == "valid" and not got:
                print("FAIL  wycheproof tcId %d (%s): valid, refused" % (t["tcId"], t["comment"]))
                bad += 1
            elif want == "invalid" and got:
                print("FAIL  wycheproof tcId %d (%s): invalid, accepted" % (t["tcId"], t["comment"]))
                bad += 1
            elif want == "acceptable":
                skipped += 1
    print("%s  Wycheproof %s: %d cases (%d marked acceptable: either answer)" %
          ("PASS" if bad == 0 else "FAIL", os.path.basename(path), n, skipped))
    return bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--backend", default="fast", choices=["fast", "mbedtls", "sha-only"])
    ap.add_argument("--random", type=int, default=200)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--wycheproof")
    args = ap.parse_args()
    rnd = random.Random(args.seed)
    with tempfile.TemporaryDirectory() as tmp:
        # the backends include the generated root key header; the tests pass their own keys
        open(tmp + "/msoc_root_pubkey.h", "w").write(
            "#include <stdint.h>\n#include <msoc_secure_boot.h>\n"
            "#define MSOC_ROOT_SIGN_TYPE MSOC_SIGN_TYPE_ECDSA384_SHA384\n"
            "#define MSOC_ROOT_SIGN_NAME \"ECDSA P-384\"\n"
            "static const uint8_t msoc_root_pubkey[97] __attribute__((unused)) = { 4 };\n")
        exe = tmp + "/driver"
        if args.backend == "sha-only":
            open(tmp + "/stub.c", "w").write(
                "#include <msoc_crypto.h>\nbool msoc_crypto_verify(const uint8_t *k, size_t kl, const uint8_t *s,"
                " size_t sl, const void *d, size_t l) { return false; }\n")
            r = subprocess.run(["gcc", "-O2", "-Wall", "-o", exe, "-I" + PLAT + "/include",
                                ROOT + "/tests/fw_crypto/driver.c", PLAT + "/msoc_sha384.c", tmp + "/stub.c"],
                               capture_output=True, text=True)
            if r.returncode != 0:
                sys.exit(r.stderr)
        else:
            build(args.backend, tmp, exe)
        d = Driver(exe)
        bad = test_sha(d, rnd, args.random)
        if args.backend != "sha-only":
            bad += test_ecdsa(d, rnd, args.random)
            if args.wycheproof:
                bad += test_wycheproof(d, args.wycheproof)
    print("RESULT %s (backend %s)" % ("PASS" if bad == 0 else "FAIL", args.backend))
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
