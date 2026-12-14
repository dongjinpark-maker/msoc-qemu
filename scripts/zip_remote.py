#!/usr/bin/env python3
"""List or extract members of a remote zip with HTTP range requests, without downloading the zip.

Usage: scripts/zip_remote.py list URL REGEX          members whose name matches (search)
       scripts/zip_remote.py get  URL OUTDIR REGEX   extract members whose whole name matches

Used by scripts/cts_fetch.sh: the CTS archive is 29.5 GiB and one module with the runner is
about 250 MiB. Only the end of the archive (its index, 48 MiB) and the chosen members are read.
"""
import io, re, sys, zipfile, urllib.request, pathlib

class Remote(io.RawIOBase):
    def __init__(self, url):
        req = urllib.request.Request(url, headers={"Range": "bytes=0-0", "User-Agent": "curl"})
        with urllib.request.urlopen(req, timeout=60) as r:
            self.url = r.geturl()
            self.size = int(r.headers["Content-Range"].split("/")[1])
        self.pos = 0; self.cache = (0, b""); self.fetched = 0
    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.pos
    def seek(self, off, whence=0):
        self.pos = off if whence == 0 else self.pos + off if whence == 1 else self.size + off
        return self.pos
    def read(self, n=-1):
        if n < 0: n = self.size - self.pos
        n = min(n, self.size - self.pos)
        if n <= 0: return b""
        cs, cb = self.cache
        if not (cs <= self.pos and self.pos + n <= cs + len(cb)):
            want = max(n, 4 << 20)
            end = min(self.size, self.pos + want) - 1
            req = urllib.request.Request(self.url, headers={"Range": f"bytes={self.pos}-{end}", "User-Agent": "curl"})
            with urllib.request.urlopen(req, timeout=300) as r: cb = r.read()
            cs = self.pos; self.cache = (cs, cb); self.fetched += len(cb)
        out = cb[self.pos - cs:self.pos - cs + n]; self.pos += len(out); return out
    def readinto(self, b):
        d = self.read(len(b)); b[:len(d)] = d; return len(d)

def main():
    mode, url = sys.argv[1], sys.argv[2]
    r = Remote(url)
    # central directory is at the end: prefetch the tail
    tail = min(r.size, 48 << 20); r.seek(r.size - tail); r.read(tail); r.seek(0)
    z = zipfile.ZipFile(r)
    infos = z.infolist()
    if mode == "list":
        rx = re.compile(sys.argv[3])
        hit = [i for i in infos if rx.search(i.filename)]
        print(f"size {r.size/2**30:.2f} GiB, entries {len(infos)}, matches {len(hit)}")
        for i in hit[:400]: print(f"{i.file_size:>12} {i.filename}")
    else:
        out = pathlib.Path(sys.argv[3]).resolve(); rx = re.compile(sys.argv[4])
        for i in infos:
            if rx.fullmatch(i.filename) and not i.is_dir():
                dst = (out / i.filename).resolve()
                assert str(dst).startswith(str(out) + "/"), i.filename
                dst.parent.mkdir(parents=True, exist_ok=True)
                with z.open(i) as s, open(dst, "wb") as d:
                    while True:
                        b = s.read(1 << 20)
                        if not b: break
                        d.write(b)
                print("got", i.file_size, i.filename)
    print(f"downloaded {r.fetched/2**20:.1f} MiB", file=sys.stderr)
main()
